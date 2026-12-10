#pragma once
#pragma once
#include <thread>
#include <functional>
#include <queue>
#include <vector>
#include <condition_variable>
#include <mutex>
#include <future>
#include <memory>
#include <cassert>
#include <atomic>
#include <random>
#include <chrono>

class ThreadPool;

// ============================================================
// Job-система с родителем (для параллельных подзадач)
// ============================================================
struct Job
{
    std::function<void()> func;
    std::atomic<int> unfinished{ 1 };
    Job* parent = nullptr;
};

inline void Finish(Job* job)
{
    if (job->unfinished.fetch_sub(1, std::memory_order_acq_rel) == 1)
    {
        if (job->parent)
        {
            Finish(job->parent);
            delete job;   // дочерний удаляется после того, как родитель учёл его завершение
        }
        // Корневой Job НЕ удаляем — им управляет вызывающий (например, unique_ptr)
    }
}

inline void Execute(Job* job)
{
    job->func();
    Finish(job);
}

template<typename F>
Job* CreateJob(F&& f)
{
    Job* job = new Job;
    job->func = std::forward<F>(f);
    return job;
}

template<typename F>
Job* CreateChild(Job* parent, F&& f)
{
    Job* job = CreateJob(std::forward<F>(f));
    job->parent = parent;
    parent->unfinished.fetch_add(1, std::memory_order_relaxed);
    return job;
}

// ============================================================
// Chase-Lev work-stealing queue
// - int64_t индексы (без переполнения)
// - std::atomic<Task*> (без гонки на std::function)
// ============================================================
class WorkStealQueue
{
public:
    using Task = std::function<void()>;

    explicit WorkStealQueue(int64_t capacity = 1024)
        : capacity(capacity),
        mask(capacity - 1),
        buffer(new std::atomic<Task*>[capacity])
    {
        assert(capacity >= 2);
        assert((capacity & (capacity - 1)) == 0);
        for (int64_t i = 0; i < capacity; ++i)
            buffer[i].store(nullptr, std::memory_order_relaxed);
        top.store(0, std::memory_order_relaxed);
        bottom.store(0, std::memory_order_relaxed);
    }

    WorkStealQueue(const WorkStealQueue&) = delete;
    WorkStealQueue& operator=(const WorkStealQueue&) = delete;

    // rvalue-ref: при неудаче task НЕ модифицируется (можно пробовать следующую очередь)
    bool push(Task&& task)
    {
        int64_t b = bottom.load(std::memory_order_relaxed);
        int64_t t = top.load(std::memory_order_acquire);
        if (b - t >= capacity) return false;

        Task* newTask = new Task(std::move(task));
        buffer[b & mask].store(newTask, std::memory_order_relaxed);
        bottom.store(b + 1, std::memory_order_release);
        return true;
    }

    Task pop()
    {
        int64_t b = bottom.load(std::memory_order_relaxed);
        if (b == 0) return nullptr;
        b -= 1;
        bottom.store(b, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_seq_cst);

        int64_t t = top.load(std::memory_order_relaxed);
        if (t <= b)
        {
            if (t == b)
            {
                if (!top.compare_exchange_strong(t, t + 1,
                    std::memory_order_seq_cst, std::memory_order_relaxed))
                {
                    bottom.store(b + 1, std::memory_order_relaxed);
                    return nullptr;
                }
                bottom.store(b + 1, std::memory_order_relaxed);
            }

            Task* ptr = buffer[b & mask].exchange(nullptr, std::memory_order_acquire);
            if (!ptr) return nullptr;
            Task task = std::move(*ptr);
            delete ptr;
            return task;
        }
        else
        {
            bottom.store(b + 1, std::memory_order_relaxed);
            return nullptr;
        }
    }

    Task steal()
    {
        int64_t t = top.load(std::memory_order_acquire);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        int64_t b = bottom.load(std::memory_order_acquire);
        if (t >= b) return nullptr;

        if (!top.compare_exchange_strong(t, t + 1,
            std::memory_order_seq_cst, std::memory_order_relaxed))
            return nullptr;

        Task* ptr = buffer[t & mask].exchange(nullptr, std::memory_order_acquire);
        if (!ptr) return nullptr;
        Task task = std::move(*ptr);
        delete ptr;
        return task;
    }

    ~WorkStealQueue()
    {
        int64_t t = top.load();
        int64_t b = bottom.load();
        for (int64_t i = t; i < b; ++i)
        {
            Task* ptr = buffer[i & mask].exchange(nullptr);
            delete ptr;
        }
        delete[] buffer;
    }

private:
    std::atomic<int64_t> top;
    std::atomic<int64_t> bottom;
    std::atomic<Task*>* buffer;
    int64_t mask;
    int64_t capacity;
};

// ============================================================
// Приоритетная очередь (high / medium / low)
// ============================================================
class PriorityWorkStealQueue
{
public:
    using Task = std::function<void()>;
    enum class Priority { High, Medium, Low };

    explicit PriorityWorkStealQueue(int64_t capacity = 1024)
        : high(capacity), medium(capacity), low(capacity) {}

    // rvalue-ref: при неудаче task НЕ модифицируется
    bool push(Task&& task, Priority p)
    {
        switch (p)
        {
        case Priority::High:
            if (high.push(std::move(task))) return true;
            [[fallthrough]];
        case Priority::Medium:
            if (medium.push(std::move(task))) return true;
            [[fallthrough]];
        case Priority::Low:
            return low.push(std::move(task));
        }
        return false;
    }

    Task pop()
    {
        Task t;
        if (counter < 5 && (t = high.pop())) { ++counter; return t; }
        if ((t = medium.pop())) { counter = 0; return t; }
        if ((t = low.pop())) { counter = 0; return t; }
        if ((t = high.pop())) { counter = 0; return t; }
        return nullptr;
    }

    Task steal()
    {
        Task t;
        if ((t = high.steal()))   return t;
        if ((t = medium.steal())) return t;
        if ((t = low.steal()))    return t;
        return nullptr;
    }

private:
    WorkStealQueue high, medium, low;
    inline static thread_local int counter = 0;
};

// ============================================================
// ThreadPool
// ============================================================
class ThreadPool
{
public:
    using Task = std::function<void()>;

    explicit ThreadPool(size_t n);
    ~ThreadPool();

    void shutdown();
    void wait();
    void push(Task task, PriorityWorkStealQueue::Priority p);

    void SubmitJob(Job* job);
    bool TryGetTask(Task& out);
    void Wait(Job* job, ThreadPool& pool);

    // Параллельный цикл: body(begin, end)
    template<typename F>
    void ParallelFor(uint32_t count, uint32_t grain, F&& body)
    {
        if (count == 0) return;
        if (grain == 0) grain = 1;

        std::vector<std::future<void>> futs;
        for (uint32_t b = 0; b < count; b += grain)
        {
            uint32_t e = (std::min)(b + grain, count);
            futs.push_back(submit([&body, b, e]() { body(b, e); }));
        }

        for (auto& f : futs)
        {
            while (f.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            {
                Task t;
                if (TryGetTask(t)) t();
                else std::this_thread::yield();
            }
            f.get();
        }
    }

    template<typename F, typename... Args>
    auto submit(F&& f, Args&&... args)
        -> std::future<std::invoke_result_t<F, Args...>>;

private:
    void DoWork(size_t id);

    std::vector<std::thread> threads;
    std::vector<std::unique_ptr<PriorityWorkStealQueue>> queues;
    inline static thread_local PriorityWorkStealQueue* local_queue = nullptr;

    std::queue<Task> global_queue;
    std::mutex global_mtx;

    std::atomic<size_t> active_tasks{ 0 };

    std::condition_variable cv;
    std::mutex cv_mtx;

    std::condition_variable done_cv;
    std::mutex done_mtx;

    std::atomic<bool> stop{ false };
};

// ============================================================
// submit (template)
// ============================================================
template<typename F, typename... Args>
auto ThreadPool::submit(F&& f, Args&&... args)
-> std::future<std::invoke_result_t<F, Args...>>
{
    using R = std::invoke_result_t<F, Args...>;

    if (stop.load(std::memory_order_acquire))
        throw std::runtime_error("ThreadPool stopped");

    auto task = std::make_shared<std::packaged_task<R()>>(
        [f = std::forward<F>(f),
        tup = std::make_tuple(std::forward<Args>(args)...)]() mutable
        {
            return std::apply(std::move(f), std::move(tup));
        }
    );
    std::future<R> fut = task->get_future();

    active_tasks.fetch_add(1, std::memory_order_relaxed);

    Task wrapper = [task, this]()
        {
            try { (*task)(); }
            catch (...) {}
            if (active_tasks.fetch_sub(1, std::memory_order_acq_rel) == 1)
                done_cv.notify_all();
        };

    if (local_queue && local_queue->push(std::move(wrapper), PriorityWorkStealQueue::Priority::Medium))
    {
        { std::lock_guard<std::mutex> l(cv_mtx); }
        cv.notify_one();
        return fut;
    }

    {
        std::lock_guard<std::mutex> lock(global_mtx);
        global_queue.push(std::move(wrapper));
    }
    { std::lock_guard<std::mutex> l(cv_mtx); }
    cv.notify_one();

    return fut;
}

template<typename In, typename Out, typename Final>
class State : public std::enable_shared_from_this<State<In, Out, Final>>
{
public:
    State(ThreadPool& p, std::function<Out(In)> f)
        : pool(p), func(std::move(f)) {}

    void setNext(std::function<void(Out, std::shared_ptr<std::promise<Final>>)> f)
    {
        std::lock_guard<std::mutex> lock(mtx);
        nextStage = std::move(f);
    }

    std::future<Final> push(In value)
    {
        auto promise = std::make_shared<std::promise<Final>>();
        auto fut = promise->get_future();
        push_impl(std::move(value), promise);
        return fut;
    }

private:
    void push_impl(In value, std::shared_ptr<std::promise<Final>> promise)
    {
        auto self = this->shared_from_this();

        // backpressure
        {
            std::unique_lock<std::mutex> lock(self->mtx);
            self->cv.wait(lock, [self]() {
                return self->inFlight < self->maxInFlight;
                });
            ++self->inFlight;
        }

        self->pool.submit([self, value = std::move(value), promise]() mutable
            {
                try
                {
                    Out current = self->func(value);

                    std::function<void(Out, std::shared_ptr<std::promise<Final>>)> next;
                    {
                        std::lock_guard<std::mutex> lock(self->mtx);
                        next = self->nextStage;
                    }

                    if (next) next(std::move(current), promise);
                    else      promise->set_value(static_cast<Final>(std::move(current)));
                }
                catch (...)
                {
                    promise->set_exception(std::current_exception());
                }

                {
                    std::lock_guard<std::mutex> lock(self->mtx);
                    --self->inFlight;
                }
                self->cv.notify_one();
            });
    }

    ThreadPool& pool;
    std::function<Out(In)> func;
    std::function<void(Out, std::shared_ptr<std::promise<Final>>)> nextStage;
    std::mutex mtx;
    std::condition_variable cv;
    size_t inFlight = 0;
    size_t maxInFlight = 10;
};