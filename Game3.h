#pragma once
#include "IDX.h"
#include <wrl.h>
#include <d3d12.h>
#include "d3dx12.h"
#include <DirectXMath.h>
#include <vector>
#include <chrono>
#include "ThreadPool.h"
class Game3 : public IDX
{
public:

	UINT LoadTextureFile(const std::wstring& path, std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& keepAlive, const std::wstring& mrPath = L"");
	Game3(UINT width, UINT height, std::wstring name);

	virtual void OnInit();
	virtual void OnUpdate();
	virtual void OnRender();
	virtual void OnDestroy();
	virtual void OnMouseWheel(float delta);
	void StepPhysics(float dt);
private:

	static const UINT FrameCount = 2;
	static const UINT MaxTextures = 8;
	std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> m_textures;
	struct Vertex
	{
		DirectX::XMFLOAT3 position;
		DirectX::XMFLOAT4 color;
		DirectX::XMFLOAT2 uv = { 0.0f, 0.0f };
		DirectX::XMFLOAT3 normal = { 0.0f, 0.0f, 1.0f };
		DirectX::XMFLOAT4 tangent = { 1, 0, 0, 1 };
	};
	//Pipeline Value
	CD3DX12_VIEWPORT m_viewport;
	CD3DX12_RECT m_scissorRect;
	Microsoft::WRL::ComPtr<IDXGISwapChain3> m_swapChain;
	Microsoft::WRL::ComPtr<ID3D12Device> my_device;
	Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_commandQueue;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_rtvHeap;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_renderTargets[FrameCount];
	Microsoft::WRL::ComPtr<ID3D12CommandAllocator> m_commandAllocator;
	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSignature;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pipelineState;
	Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> m_commandList;
	UINT m_rtvDescriptorHeapSize;

	//Depth
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_dsvHeap;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_depthBuffer;

	//App Resource
	Microsoft::WRL::ComPtr<ID3D12Resource> m_vertexBuffer;
	D3D12_VERTEX_BUFFER_VIEW m_vertexBufferViews;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_indexBuffer;
	D3D12_INDEX_BUFFER_VIEW m_indexBufferView = {};

	struct Particle3D
	{
		DirectX::XMFLOAT3 pos, vel;
		float life, maxLife, size;
	};
	static const UINT MaxParticles = 1000;
	static const UINT MaxFxQuads = MaxParticles + 8;   // частицы + ореолы

	static const int MaxLights = 8;

	struct PointLight
	{
		DirectX::XMFLOAT3 pos;   float range;      // позиция + радиус действия
		DirectX::XMFLOAT3 color; float intensity;  // цвет + яркость
	};

	struct LightData
	{
		DirectX::XMFLOAT4 ambient;   // фоновый свет
		int   count;
		float pad[3];
		PointLight lights[MaxLights];
		DirectX::XMFLOAT4X4 lightVP[3];
		DirectX::XMFLOAT4   splits;
	};

	// в классе:
	Microsoft::WRL::ComPtr<ID3D12Resource> m_lightBuffer;
	LightData* m_lightMapped = nullptr;
	static const UINT NumCascades = 3;
	static const UINT CascadeSize = 1024;
	struct Constants
	{
		DirectX::XMFLOAT4X4 mvp;
		DirectX::XMFLOAT4X4 world;
		float time;
		float pulse;
		float mode;      // 0 = объект с освещением, 1 = свечение
		float pad;
		DirectX::XMFLOAT4 lightDir;   // направление, В КОТОРОМ летит свет
		DirectX::XMFLOAT4 camPos;     // положение камеры (для блика)
		DirectX::XMFLOAT4 material = { 0.0f, 0.5f, 0.0f, 0.0f };
		DirectX::XMFLOAT2 screenSize;
	};
	Constants m_constants = {};
	UINT m_textureCount = 1;                  // пара 0 занята процедурной шахматкой
	UINT m_srvInc = 0;
	DirectX::XMFLOAT4X4 m_worldCube, m_worldSphere, m_identity;
	float m_time = 0.0f;

	DirectX::XMFLOAT4X4 m_viewProj;
	DirectX::XMFLOAT3 m_camRight, m_camUp;

	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pipelineStateGlow;

	std::vector<Particle3D> m_particles;
	float m_spawnAccum = 0.0f;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_fxBuffer;
	UINT32* m_fxMapped = nullptr;
	D3D12_VERTEX_BUFFER_VIEW m_fxView = {};
	UINT m_fxVertexCount = 0;

	void AddBillboard(std::vector<Vertex>& v, DirectX::XMFLOAT3 c, float size, DirectX::XMFLOAT4 col);
	void UpdateEffects(float dt);
	struct DirLight
	{
		DirectX::XMFLOAT3 dir = { 0.5f, -0.7f, 0.6f };
		float distance = 25.0f;
	};

	std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> m_normalMaps;
	void SetNormalSlot(UINT k, const UINT8* px, int w, int h,
		std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& keepAlive);
	std::vector<UINT8> GetNormalData();

	void SetMRSlot(UINT k, const UINT8* px, int w, int h, std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& keepAlive);

	std::vector<UINT8> GetMRData();

	struct Camera
	{
		float yaw = 0.0f, pitch = 0.2f, radius = 6.0f;   // подставь свои прежние стартовые значения
		DirectX::XMFLOAT3 target = { 0, 0, 0 };

		DirectX::XMFLOAT3 position{}, right{}, up{};
		DirectX::XMFLOAT4X4 view{}, proj{};              // XMFLOAT4X4, чтобы не мучиться с выравниванием

		void Update(float aspect)
		{
			using namespace DirectX;
			float cp = cosf(pitch);
			XMVECTOR eye = XMVectorSet(target.x + radius * cp * sinf(yaw),
				target.y + radius * sinf(pitch),
				target.z - radius * cp * cosf(yaw), 1.0f);
			XMStoreFloat3(&position, eye);

			XMMATRIX v = XMMatrixLookAtLH(eye, XMLoadFloat3(&target), XMVectorSet(0, 1, 0, 0));
			XMStoreFloat4x4(&view, v);
			XMStoreFloat4x4(&proj, XMMatrixPerspectiveFovLH(XM_PIDIV4, aspect, 0.1f, 100.0f));

			right = { view._11, view._21, view._31 };
			up = { view._12, view._22, view._32 };
		}
	};
	DirectX::XMFLOAT3 m_modelHalf = { 0.5f, 0.5f, 0.5f };
	struct Material
	{
		DirectX::XMFLOAT4 tint = { 1, 1, 1, 1 };         // пока не используется
		float pulse = 0.0f;
		bool  glow = false;
		DirectX::XMFLOAT3 glowColor = { 1, 1, 1 };
		float glowSize = 1.0f;
		UINT textureId = 0;
		float metallic = 0.0f;
		float roughness = 0.5f;
	};

	struct Mesh
	{
		UINT indexCount;    // сколько индексов у объекта
		UINT firstIndex;    // с какого индекса в общем буфере он начинается
		INT  baseVertex;    // с какой вершины в общем буфере он начинается
	};
	Mesh m_cube = {};
	Mesh m_sphere = {};
	float m_angle = 0.0f;
	DirectX::XMFLOAT4X4 m_mvpCube;
	DirectX::XMFLOAT4X4 m_mvpSphere;

	//Sync Objects
	UINT m_frameIndex;
	HANDLE m_fenceEvent;
	Microsoft::WRL::ComPtr<ID3D12Fence> m_fence;
	UINT64 m_fenceValue;

	float m_yaw = 0.0f;
	float m_pitch = 0.2f;       // чуть сверху
	float m_radius = 4.0f;      // то же расстояние, что было (-4)
	bool m_dragging = false;
	POINT m_lastMouse = {};
	void CreateTextureWithMips(const UINT8* rgba, UINT w, UINT h, Microsoft::WRL::ComPtr<ID3D12Resource>& tex, Microsoft::WRL::ComPtr<ID3D12Resource>& upload,DXGI_FORMAT fmt = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB);

	static const UINT TextureWidth = 256;
	static const UINT TextureHeight = 256;
	static const UINT TexturePixelSize = 4;

	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_srvHeap;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_texture;

	struct SceneObject
	{
		int   meshId = 0;                                // 0 куб, 1 шар, 2 пол
		DirectX::XMFLOAT3 pos = { 0, 0, 0 };
		float scale = 1.0f;

		DirectX::XMFLOAT3 rot = { 0, 0, 0 };
		DirectX::XMFLOAT3 rotSpeed = { 0, 0, 0 };

		Material mat;

		bool  dynamic = false;
		float restitution = 0.6f;
		float friction = 0.15f;      // ?: чем больше, тем быстрее тормозит
		bool  asleep = false;
		float sleepTimer = 0.0f;
		DirectX::XMFLOAT3 vel = { 0, 0, 0 };

		DirectX::XMFLOAT4X4 mvp, world;
		DirectX::XMFLOAT4X4 lightMvpC[NumCascades];
		bool visible = true;   // ← ДОБАВИТЬ
	};

	static constexpr DXGI_FORMAT HdrFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

	Microsoft::WRL::ComPtr<ID3D12Resource>        m_hdrResolved;        // обычная (не MSAA) HDR-текстура
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>  m_hdrSrvHeap;         // 1 SRV на m_hdrResolved
	Microsoft::WRL::ComPtr<ID3D12RootSignature>   m_tonemapRoot;
	Microsoft::WRL::ComPtr<ID3D12PipelineState>   m_pipelineStateTonemap;

	static const UINT BloomLevels = 4;
	struct PostCB { float texel[2]; float dir[2]; float threshold, knee, intensity, exposure; };

	Microsoft::WRL::ComPtr<ID3D12Resource>       m_bloomA[BloomLevels], m_bloomB[BloomLevels];
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_bloomRtvHeap, m_postSrvHeap;
	UINT m_bloomW[BloomLevels], m_bloomH[BloomLevels];
	Microsoft::WRL::ComPtr<ID3D12RootSignature>  m_postRoot;   // m_tonemapRoot уже есть
	Microsoft::WRL::ComPtr<ID3D12PipelineState>  m_psoBright, m_psoBlur, m_psoCopy;

	SceneObject& AddObject(int mesh, DirectX::XMFLOAT3 pos, float scale);

	DirLight m_sun;
	Camera   m_cam;
	Mesh m_model = {};
	static const UINT MsaaSamples = 4;

	Microsoft::WRL::ComPtr<ID3D12Resource>       m_msaaRT;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_msaaRtvHeap;
	const Mesh& MeshOf(int id) const { return id == 0 ? m_cube : id == 1 ? m_sphere : id == 2 ? m_floor : id == 10 ? m_terrain
		: m_model;
	}
	Mesh LoadObj(const std::wstring& path, std::vector<Vertex>& verts, std::vector<UINT32>& idx);
	Microsoft::WRL::ComPtr<ID3D12Resource>       m_shadowMap;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_shadowDsvHeap;
	Microsoft::WRL::ComPtr<ID3D12PipelineState>  m_pipelineStateShadow;
	D3D12_VIEWPORT m_shadowViewport;
	D3D12_RECT     m_shadowScissor;
	bool m_spaceWas = false;
	// в классе:
	std::vector<SceneObject> m_objects;
	decltype(m_cube) m_floor;   // тот же тип, что у m_cube и m_sphere
	static const UINT ShadowMapSize = 2048;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pipelineStateSky;
	DirectX::XMFLOAT4X4 m_invViewProj;
	std::chrono::steady_clock::time_point m_lastTime;
	bool  m_timeInit = false;
	float m_physAccum = 0.0f;
	std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> m_mrMaps;
	std::vector<UINT8> GetTextureData();
	void LoadPipeline();
	void LoadAssets();
	void PopulateCommandList();
	void WaitforPreviousFrame();
	//SSAO
	struct SsaoCB
	{
		DirectX::XMFLOAT4 viewRight, viewUp, viewFwd;   // xyz: оси камеры
		DirectX::XMFLOAT4 proj;                         // x=proj11, y=proj22, z=radius, w=bias
		DirectX::XMFLOAT4 screen;                       // x=w, y=h
		DirectX::XMFLOAT4 kernel[16];
	};
	//IBR
	static const UINT EnvSize = 256, EnvMips = 6, IrrSize = 32, LutSize = 256;

	Microsoft::WRL::ComPtr<ID3D12Resource>       m_envCube, m_irrCube, m_prefCube, m_brdfLut;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_iblRtvHeap, m_iblGenHeap;
	Microsoft::WRL::ComPtr<ID3D12RootSignature>  m_iblRoot;
	Microsoft::WRL::ComPtr<ID3D12PipelineState>  m_psoEnv, m_psoIrr, m_psoPref, m_psoLut;
	void CreateIbl();

	Microsoft::WRL::ComPtr<ID3D12Resource> m_gbuffer, m_ssaoDepth, m_ssaoRaw, m_ssaoBlur, m_ssaoCB;
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_ssaoRtvHeap, m_ssaoDsvHeap, m_ssaoSrvHeap;
	Microsoft::WRL::ComPtr<ID3D12RootSignature> m_ssaoRoot;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_pipelineStatePrepass, m_psoSsao, m_psoSsaoBlur;
	SsaoCB* m_ssaoCBMapped = nullptr;
	float m_ssaoRadius = 0.5f, m_ssaoBias = 0.03f;
	void CreateSsaoResources();

	//For gITFLoader
	struct SkinVertex
	{
		DirectX::XMFLOAT3 position;
		DirectX::XMFLOAT3 normal;
		DirectX::XMFLOAT2 uv;
		UINT16 bones[4];        // èíäåêñû êîñòåé
		float  weights[4];      // ñóììà = 1
	};

	struct Bone
	{
		int parent = -1;                    // ðîäèòåëü âñåãäà ðàíüøå ðåá¸íêà
		DirectX::XMFLOAT4X4 invBind;        // inverse bind matrix
		DirectX::XMFLOAT3 t = { 0, 0, 0 };  // ëîêàëüíàÿ ïîçà ïîêîÿ
		DirectX::XMFLOAT4 r = { 0, 0, 0, 1 };
		DirectX::XMFLOAT3 s = { 1, 1, 1 };
		std::string name;
	};

	template<class T> struct AnimKey { float time; T value; };

	struct BoneTrack
	{
		std::vector<AnimKey<DirectX::XMFLOAT3>> pos, scale;
		std::vector<AnimKey<DirectX::XMFLOAT4>> rot;
	};

	struct AnimClip
	{
		std::string name;
		float duration = 0.0f;
		std::vector<BoneTrack> tracks;      // ïî îäíîé íà êîñòü
	};

	struct SkinnedModel
	{
		std::vector<SkinVertex> verts;
		std::vector<UINT32> idx;
		std::vector<Bone> bones;
		std::vector<AnimClip> clips;
		std::vector<unsigned char> texData;
	};
	template<class T>
	static void FindKeys(const std::vector<AnimKey<T>>& k, float t, size_t& a, size_t& b, float& f)
	{
		if (k.size() == 1 || t <= k.front().time) { a = b = 0; f = 0; return; }
		if (t >= k.back().time) { a = b = k.size() - 1; f = 0; return; }
		size_t i = 1;
		while (k[i].time < t) ++i;
		a = i - 1; b = i;
		f = (t - k[a].time) / (k[b].time - k[a].time);
	}
	bool LoadGltf(const std::string& path, SkinnedModel& out);

	void EvaluatePose(const SkinnedModel& m, const AnimClip* clip, float time,
		std::vector<DirectX::XMFLOAT4X4>& skin);
	void TestBindPose(const SkinnedModel& m);

   //SkinVertex
	static const UINT MaxBones = 32;

	SkinnedModel m_skinModel;
	bool m_hasSkin = false;
	float m_animTime = 0.0f;

	Microsoft::WRL::ComPtr<ID3D12Resource> m_skinVB, m_skinIB, m_boneBuf;
	D3D12_VERTEX_BUFFER_VIEW m_skinVBV{};
	D3D12_INDEX_BUFFER_VIEW  m_skinIBV{};
	UINT m_skinIndexCount = 0;
	DirectX::XMFLOAT4X4* m_boneMapped = nullptr;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoSkin;
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoSkinShadow, m_psoSkinPrepass;
	struct LocalPose { DirectX::XMFLOAT3 t, s; DirectX::XMFLOAT4 r; };

	static void BlendPoses(const std::vector<LocalPose>& A, const std::vector<LocalPose>& B,
		float w, std::vector<LocalPose>& out)
	{
		using namespace DirectX;
		out.resize(A.size());
		for (size_t i = 0; i < A.size(); ++i)
		{
			XMStoreFloat3(&out[i].t, XMVectorLerp(XMLoadFloat3(&A[i].t), XMLoadFloat3(&B[i].t), w));
			XMStoreFloat3(&out[i].s, XMVectorLerp(XMLoadFloat3(&A[i].s), XMLoadFloat3(&B[i].s), w));
			XMStoreFloat4(&out[i].r, XMQuaternionSlerp(XMLoadFloat4(&A[i].r), XMLoadFloat4(&B[i].r), w));
		}
	}

	int   m_clipCur = 0, m_clipPrev = 0;
	float m_timeCur = 0, m_timePrev = 0;
	float m_fade = 1.0f;                 // 1 = только текущий
	static constexpr float FadeTime = 0.25f;

	void PlayClip(int idx)
	{
		if (idx == m_clipCur) return;
		m_clipPrev = m_clipCur; m_timePrev = m_timeCur;
		m_clipCur = idx; m_timeCur = 0; m_fade = 0.0f;
	}
	void SampleClip(const SkinnedModel& m, const AnimClip* clip, float time,
		std::vector<LocalPose>& out);
	void PoseToSkin(const SkinnedModel& m, const std::vector<LocalPose>& pose,
		std::vector<DirectX::XMFLOAT4X4>& skin);

	//Two bone IDK
	struct JointLimits
	{
		float minBend = 0.7f;      // 40 градусов в радианах
		float maxBend = 2.97f;     // 170 градусов
		float softZone = 0.15f;    // Зона смягчения

		float coneAngle = DirectX::XMConvertToRadians(60.0f); // Насколько бедро может отклоняться (конус)
		float twistMin = DirectX::XMConvertToRadians(-20.0f); // Скручивание назад
		float twistMax = DirectX::XMConvertToRadians(20.0f);  // Скручивание вперед
		
	};
	struct IKChain
	{
		int root = -1, mid = -1, end = -1;       // индексы костей
		DirectX::XMFLOAT3 target = { 0, 0, 0 };  // цель в пространстве МОДЕЛИ (после зеркала Z)
		DirectX::XMFLOAT3 pole = { 0, 0, 1 };    // куда смотрит сгиб (колено/локоть), тоже в пространстве модели
		float weight = 0.0f;      
		// 0 = выкл, 1 = полностью
		JointLimits limits;
	};
	int  FindBone(const SkinnedModel& m, const char* name);
	IKChain m_ikLegFront;
	IKChain m_ikLegL, m_ikLegR;
	IKChain m_ikLegFrontL;
	int m_hips = -1;
	float m_pelvisDropSmooth = 0.0f;
	float m_footHeight = 0.0;

	/*void SolveTwoBoneIK(const SkinnedModel & m, std::vector<LocalPose>&pose, const IKChain & ik);*/
	
	void  ComputeGlobals(const SkinnedModel& m, const std::vector<LocalPose>& pose,
		std::vector<DirectX::XMMATRIX>& G);
	float GroundHeight(float x, float z);
	void  ApplyFootIK(std::vector<LocalPose>& pose, const DirectX::XMMATRIX& objModel, float dt);

	float m_fpsAccum = 0.0f; int m_fpsFrames = 0;
	bool m_f5Was = false;
	bool ReloadShaders();

	struct DbgVertex { DirectX::XMFLOAT3 pos; DirectX::XMFLOAT4 col; };
	static const UINT MaxDbgVerts = 65536;
	std::vector<DbgVertex> m_dbg;
	bool m_dbgOn = false, m_f3Was = false;
	Microsoft::WRL::ComPtr<ID3D12Resource> m_dbgBuf;
	DbgVertex* m_dbgMapped = nullptr;
	D3D12_VERTEX_BUFFER_VIEW m_dbgView{};
	Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoDbg;
	UINT m_dbgCount = 0;

	void DbgLine(DirectX::XMFLOAT3 a, DirectX::XMFLOAT3 b, DirectX::XMFLOAT4 c)
	{
		if (m_dbg.size() + 2 <= MaxDbgVerts) {
			m_dbg.push_back({ a, c }); m_dbg.push_back({ b, c });
		}
	}
	void DbgCross(DirectX::XMFLOAT3 p, float s, DirectX::XMFLOAT4 c)
	{
		DbgLine({ p.x - s,p.y,p.z }, { p.x + s,p.y,p.z }, c);
		DbgLine({ p.x,p.y - s,p.z }, { p.x,p.y + s,p.z }, c);
		DbgLine({ p.x,p.y,p.z - s }, { p.x,p.y,p.z + s }, c);
	}

	static const UINT MaxStamps = 16;
	Microsoft::WRL::ComPtr<ID3D12QueryHeap> m_qHeap;
	Microsoft::WRL::ComPtr<ID3D12Resource>  m_qRead;
	UINT m_stampCount = 0;
	UINT64 m_tsFreq = 0;
	float m_passMs[MaxStamps] = {};
	const char* m_passName[MaxStamps] = {};

    //Cascade tiny
   // вместо старого ShadowMapSize

	float m_cascadeSplit[NumCascades] = {};
	DirectX::XMFLOAT4X4 m_cascadeVP[NumCascades];   // не нужно, если считаем в LightData
	Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_cascadeDsvHeap;
	bool m_f4Was = false;
	bool m_debugCascades = false;

	std::unique_ptr<ThreadPool> m_pool;
	void SolveTwoBoneIK(const SkinnedModel& m, std::vector<LocalPose>& pose,
		const IKChain& ik, std::vector<DirectX::XMMATRIX>& G);

	void ApplyFootIK(std::vector<LocalPose>& pose, const DirectX::XMMATRIX& objModel,
		std::vector<DirectX::XMMATRIX>& G, float dt);

	struct FoxInstance
	{
		int sceneObj = -1;             // индекс в m_objects (meshId == 100)

		// GPU bone buffer — per fox
	/*	Microsoft::WRL::ComPtr<ID3D12Resource> boneBuf;
		DirectX::XMFLOAT4X4* boneMapped = nullptr;*/

		// Animation state
		int clipCur = 0, clipPrev = 0;
		float timeCur = 0, timePrev = 0;
		float fade = 1.0f;

		// Bones
		int hips = -1;

		// IK chains
		IKChain ikLegL, ikLegR, ikLegFront;

		// Per-frame temp (allocated once)
		std::vector<LocalPose> pose;
		std::vector<LocalPose> pa, pb;
		std::vector<DirectX::XMMATRIX> G;

		// Smoothing
		float pelvisDropSmooth = 0.0f;
		float footHeight = 0.0f;
		bool falling = false;

		UINT instanceIndex = 0;   // слот в структурированном буфере
		UINT boneOffset = 0;

	};

	std::vector<FoxInstance> m_foxes;

	// Новые методы
	int  AddFox(DirectX::XMFLOAT3 pos, float scale = 0.01f);
	void UpdateFox(FoxInstance& fox, const DirectX::XMMATRIX& model, float dt, bool moving, bool run); 
	void ApplyFootIK(FoxInstance& fox, const DirectX::XMMATRIX& objModel, float dt);

	UINT m_foxTextureId = 0;

	// ─── Async texture ───────────────────────────────────────
	struct RawImage
	{
		std::vector<uint8_t> pixels;
		int width = 0, height = 0;
	};

	struct AsyncTextureJob
	{
		std::future<RawImage> future;
		UINT textureId = 0;
	};

	std::vector<AsyncTextureJob> m_pendingTextures;
	std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> m_asyncUploadKeep;

	UINT LoadTextureFileAsync(const std::wstring& path);
	//2 вариант подгрузки текстур 
	void PollAsyncTextures();

	void CreateTextureWithMipsExternal(
		const UINT8* rgba, UINT w, UINT h,
		Microsoft::WRL::ComPtr<ID3D12Resource>& tex,
		Microsoft::WRL::ComPtr<ID3D12Resource>& upload);
	// ─── Terrain ─────────────────────────────────────────────
	static const int   TerrainMapSize = 256;     // разрешение heightmap
	static constexpr float TerrainWorldSize = 32.0f;   // мировые размеры (32×32 м)
	static const int   TerrainGridSize = 128;     // вершин в меше (128×128)

	std::vector<float> m_heightmap;   // TerrainMapSize × TerrainMapSize
	Mesh m_terrain = {};

	float SampleHeight(float x, float z) const;   // bilinear
	void  GenerateHeightmap(int seed);
	Mesh BuildTerrainMesh(std::vector<Vertex>& verts, std::vector<UINT32>& idx);

	// === Instancing лис ===
	static const UINT MaxFoxInstances = 256;
	UINT m_visibleFoxCount = 0;
	struct FoxInstanceGPU
	{
		DirectX::XMFLOAT4X4 mvp;
		DirectX::XMFLOAT4X4 world;
		DirectX::XMFLOAT4X4 lightMvp[NumCascades];
		DirectX::XMFLOAT4 material;     // metallic, roughness
		DirectX::XMFLOAT4 boneRange;    // x = bone offset, y = count
	};  // ~320 байт

	Microsoft::WRL::ComPtr<ID3D12Resource> m_foxInstanceBuf;
	FoxInstanceGPU* m_foxInstanceMapped = nullptr;

	Microsoft::WRL::ComPtr<ID3D12Resource> m_allFoxBonesBuf;
	DirectX::XMFLOAT4X4* m_allFoxBonesMapped = nullptr;

	struct FoxController {
		int   foxIndex = 0;
		float speedWalk = 2.0f, speedRun = 5.0f, turnSpeed = 10.0f;
		float radius = 0.3f;          // для столкновений с кубами
		bool  moving = false, run = false;
	};
	FoxController m_ctl;
	float m_modelYawOffset = 0.0f;       // подобрать: 0, XM_PIDIV2, XM_PI, -XM_PIDIV2
	bool  m_ePrev = false;

	void UpdateController(float dt, bool focused);
};
