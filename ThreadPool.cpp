#include "ThreadPool.h"

// ================= WORKER =================
void ThreadPool::DoWork(size_t id)
{
    local_queue = queues[id].get();
    thread_local std::mt19937 gen(std::random_device{}());

    int idle = 0;

    while (true)
    {
        if (stop.load(std::memory_order_acquire) &&
            active_tasks.load(std::memory_order_acquire) == 0)
            break;

        Task task = local_queue->pop();

        if (!task)
        {
            std::uniform_int_distribution<size_t> dist(0, queues.size() - 1);
            for (int i = 0; i < 3; ++i)
            {
                size_t victim = dist(gen);
                if (victim == id) continue;
                task = queues[victim]->steal();
                if (task) break;
            }
        }

        if (!task)
        {
            std::lock_guard<std::mutex> lock(global_mtx);
            if (!global_queue.empty())
            {
                task = std::move(global_queue.front());
                global_queue.pop();
            }
        }

        if (task)
        {
            idle = 0;
            try { task(); }
            catch (...) {}
        }
        else
        {
            if (idle < 10) { ++idle; }
            else if (idle < 20) { ++idle; std::this_thread::yield(); }
            else
            {
                std::unique_lock<std::mutex> lock(cv_mtx);
                cv.wait(lock, [this]()
                    {
                        return stop.load(std::memory_order_acquire) ||
                            active_tasks.load(std::memory_order_acquire) > 0;
                    });
            }
        }
    }
}

// ================= CTOR =================
ThreadPool::ThreadPool(size_t n)
{
    queues.resize(n);
    for (size_t i = 0; i < n; ++i)
        queues[i] = std::make_unique<PriorityWorkStealQueue>();

    for (size_t i = 0; i < n; ++i)
        threads.emplace_back([this, i]() { DoWork(i); });
}

// ================= PUSH =================
void ThreadPool::push(Task task, PriorityWorkStealQueue::Priority p)
{
    if (local_queue && local_queue->push(std::move(task), p))
    {
        { std::lock_guard<std::mutex> l(cv_mtx); }
        cv.notify_one();
        return;
    }

    {
        std::lock_guard<std::mutex> lock(global_mtx);
        global_queue.push(std::move(task));
    }
    { std::lock_guard<std::mutex> l(cv_mtx); }
    cv.notify_one();
}

// ================= SUBMIT JOB =================
void ThreadPool::SubmitJob(Job* job)
{
    active_tasks.fetch_add(1, std::memory_order_relaxed);

    Task wrapper = [job, this]()
        {
            Execute(job);
            if (active_tasks.fetch_sub(1, std::memory_order_acq_rel) == 1)
                done_cv.notify_all();
        };

    if (local_queue && local_queue->push(std::move(wrapper), PriorityWorkStealQueue::Priority::Medium))
    {
        { std::lock_guard<std::mutex> l(cv_mtx); }
        cv.notify_one();
        return;
    }

    {
        std::lock_guard<std::mutex> lock(global_mtx);
        global_queue.push(std::move(wrapper));
    }
    { std::lock_guard<std::mutex> l(cv_mtx); }
    cv.notify_one();
}

// ================= TRY GET TASK (для Wait) =================
bool ThreadPool::TryGetTask(Task& out)
{
    if (local_queue)
    {
        if (auto t = local_queue->pop()) { out = std::move(t); return true; }
    }

    for (auto& q : queues)
    {
        if (q.get() != local_queue)
        {
            if (auto t = q->steal()) { out = std::move(t); return true; }
        }
    }

    {
        std::lock_guard<std::mutex> lock(global_mtx);
        if (!global_queue.empty())
        {
            out = std::move(global_queue.front());
            global_queue.pop();
            return true;
        }
    }
    return false;
}

// ================= WAIT (с помощью) =================
void ThreadPool::Wait(Job* job, ThreadPool& pool)
{
    ThreadPool::Task t;
    while (job->unfinished.load(std::memory_order_acquire) > 0)
    {
        if (pool.TryGetTask(t)) t();
        else std::this_thread::yield();
    }
}

// ================= SHUTDOWN =================
void ThreadPool::shutdown()
{
    stop.store(true, std::memory_order_release);
    cv.notify_all();

    {
        std::unique_lock<std::mutex> lock(done_mtx);
        done_cv.wait(lock, [this]()
            {
                return active_tasks.load(std::memory_order_acquire) == 0;
            });
    }

    cv.notify_all();

    for (auto& t : threads)
        if (t.joinable()) t.join();
}

void ThreadPool::wait()
{
    std::unique_lock<std::mutex> lock(done_mtx);
    done_cv.wait(lock, [this]()
        {
            return active_tasks.load(std::memory_order_acquire) == 0;
        });
}

// ================= DTOR =================
ThreadPool::~ThreadPool()
{
    shutdown();
}