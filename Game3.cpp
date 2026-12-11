#define _CRT_SECURE_NO_WARNINGS
#include "Game3.h"
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#define CGLTF_IMPLEMENTATION
#include "cgltf.h"
#include <d3d12.h>
#include "d3dx12.h"
#include <d3dcompiler.h>
#include <wrl.h>
#include "Window.h"
#include <stdexcept>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <map>
#include <tuple>
#include <cfloat>
#include <iostream>
#include <DirectXMath.h>


static void SwingTwist(DirectX::XMVECTOR q, DirectX::XMVECTOR axis, DirectX::XMVECTOR& swing, DirectX::XMVECTOR& twist)
{
	DirectX::XMVECTOR v = DirectX::XMVectorSet(DirectX::XMVectorGetX(q), DirectX::XMVectorGetY(q), DirectX::XMVectorGetZ(q), 0);
	DirectX::XMVECTOR proj = DirectX::XMVectorMultiply(axis, DirectX::XMVector3Dot(v, axis));
	twist = DirectX::XMQuaternionNormalize(DirectX::XMVectorSetW(proj, DirectX::XMVectorGetW(q)));
	swing = DirectX::XMQuaternionMultiply(q, DirectX::XMQuaternionInverse(twist));
}
static std::vector<UINT8> Downsample(const UINT8* src, UINT w, UINT h, UINT& outW, UINT& outH)
{
	outW = (std::max)(1u, w / 2);
	outH = (std::max)(1u, h / 2);
	std::vector<UINT8> dst(outW * outH * 4);

	for (UINT y = 0; y < outH; ++y)
		for (UINT x = 0; x < outW; ++x)
			for (UINT c = 0; c < 4; ++c)
			{
				UINT sum = 0;
				for (UINT dy = 0; dy < 2; ++dy)
					for (UINT dx = 0; dx < 2; ++dx)
					{
						UINT sx = (std::min)(x * 2 + dx, w - 1);    // для нечётных размеров не выходим за край
						UINT sy = (std::min)(y * 2 + dy, h - 1);
						sum += src[(sy * w + sx) * 4 + c];
					}
				dst[(y * outW + x) * 4 + c] = (UINT8)((sum + 2) / 4);
			}
	return dst;
}

// создаёт текстуру со всей цепочкой уровней и записывает копирование в список команд
void Game3::CreateTextureWithMips(const UINT8* rgba, UINT w, UINT h,
	Microsoft::WRL::ComPtr<ID3D12Resource>& tex, Microsoft::WRL::ComPtr<ID3D12Resource>& upload, DXGI_FORMAT fmt)
{
	// 1. цепочка уровней на процессоре
	std::vector<std::vector<UINT8>> levels;
	std::vector<UINT> lw, lh;
	levels.push_back(std::vector<UINT8>(rgba, rgba + (size_t)w * h * 4));
	lw.push_back(w);
	lh.push_back(h);
	while (lw.back() > 1 || lh.back() > 1)
	{
		UINT nw, nh;
		std::vector<UINT8> next = Downsample(levels.back().data(), lw.back(), lh.back(), nw, nh);
		levels.push_back(std::move(next));
		lw.push_back(nw);
		lh.push_back(nh);
	}
	const UINT mips = (UINT)levels.size();

	// 2. ресурс с нужным числом уровней
	D3D12_RESOURCE_DESC desc = {};
	desc.MipLevels = (UINT16)mips;
	desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
	desc.Width = w;
	desc.Height = h;
	desc.DepthOrArraySize = 1;
	desc.SampleDesc.Count = 1;
	desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;

	CD3DX12_HEAP_PROPERTIES defProps(D3D12_HEAP_TYPE_DEFAULT);
	my_device->CreateCommittedResource(&defProps, D3D12_HEAP_FLAG_NONE, &desc,
		D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex));

	// 3. upload-буфер на все уровни сразу
	const UINT64 uploadSize = GetRequiredIntermediateSize(tex.Get(), 0, mips);
	CD3DX12_HEAP_PROPERTIES upProps(D3D12_HEAP_TYPE_UPLOAD);
	CD3DX12_RESOURCE_DESC upDesc = CD3DX12_RESOURCE_DESC::Buffer(uploadSize);
	my_device->CreateCommittedResource(&upProps, D3D12_HEAP_FLAG_NONE, &upDesc,
		D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload));

	// 4. по одному описанию данных на каждый уровень
	std::vector<D3D12_SUBRESOURCE_DATA> subs(mips);
	for (UINT i = 0; i < mips; ++i)
	{
		subs[i].pData = levels[i].data();
		subs[i].RowPitch = lw[i] * 4;
		subs[i].SlicePitch = subs[i].RowPitch * lh[i];
	}
	UpdateSubresources(m_commandList.Get(), tex.Get(), upload.Get(), 0, 0, mips, subs.data());

		CD3DX12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::Transition(tex.Get(),
			D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		m_commandList->ResourceBarrier(1, &barrier);
}
void Game3::CreateTextureWithMipsExternal(
	const UINT8* rgba, UINT w, UINT h,
	Microsoft::WRL::ComPtr<ID3D12Resource>& tex,
	Microsoft::WRL::ComPtr<ID3D12Resource>& upload)
{
	// 1. цепочка уровней на процессоре
	std::vector<std::vector<UINT8>> levels;
	std::vector<UINT> lw, lh;
	levels.push_back(std::vector<UINT8>(rgba, rgba + (size_t)w * h * 4));
	lw.push_back(w);
	lh.push_back(h);
	while (lw.back() > 1 || lh.back() > 1)
	{
		UINT nw, nh;
		std::vector<UINT8> next = Downsample(levels.back().data(), lw.back(), lh.back(), nw, nh);
		levels.push_back(std::move(next));
		lw.push_back(nw);
		lh.push_back(nh);
	}
	const UINT mips = (UINT)levels.size();

	// 2. ресурс с нужным числом уровней
	D3D12_RESOURCE_DESC desc = {};
	desc.MipLevels = (UINT16)mips;
	desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
	desc.Width = w;
	desc.Height = h;
	desc.DepthOrArraySize = 1;
	desc.SampleDesc.Count = 1;
	desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;

	CD3DX12_HEAP_PROPERTIES defProps(D3D12_HEAP_TYPE_DEFAULT);
	my_device->CreateCommittedResource(&defProps, D3D12_HEAP_FLAG_NONE, &desc,
		D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex));

	// 3. upload-буфер на все уровни сразу
	const UINT64 uploadSize = GetRequiredIntermediateSize(tex.Get(), 0, mips);
	CD3DX12_HEAP_PROPERTIES upProps(D3D12_HEAP_TYPE_UPLOAD);
	CD3DX12_RESOURCE_DESC upDesc = CD3DX12_RESOURCE_DESC::Buffer(uploadSize);
	my_device->CreateCommittedResource(&upProps, D3D12_HEAP_FLAG_NONE, &upDesc,
		D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload));

	Microsoft::WRL::ComPtr<ID3D12CommandAllocator>    alloc;
	Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> cmd;
	my_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
	my_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
		alloc.Get(), nullptr, IID_PPV_ARGS(&cmd));

	std::vector<D3D12_SUBRESOURCE_DATA> subs(mips);
	for (UINT i = 0; i < mips; ++i)
	{
		subs[i].pData = levels[i].data();
		subs[i].RowPitch = lw[i] * 4;
		subs[i].SlicePitch = subs[i].RowPitch * lh[i];
	}
	UpdateSubresources(cmd.Get(), tex.Get(), upload.Get(), 0, 0, mips, subs.data());

	CD3DX12_RESOURCE_BARRIER barrier =
		CD3DX12_RESOURCE_BARRIER::Transition(
			tex.Get(),
			D3D12_RESOURCE_STATE_COPY_DEST,
			D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

	cmd->ResourceBarrier(1, &barrier);

	cmd->Close();
	ID3D12CommandList* lists[] = { cmd.Get() };
	m_commandQueue->ExecuteCommandLists(1, lists);
	WaitforPreviousFrame();

}
//UINT Game3::LoadTextureFile(const std::wstring& path,
//	std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& keepAlive)
//{
//	std::wcout << L"Loading texture: " << path << std::endl;
//
//	if (m_textureCount >= MaxTextures)
//		throw std::runtime_error("too many textures");
//
//	FILE* f = nullptr;
//
//	errno_t err = _wfopen_s(&f, path.c_str(), L"rb");
//
//	if (err != 0 || !f)
//	{
//		std::wcerr << L"Cannot open texture: " << path << std::endl;
//		std::cerr << "errno: " << err << std::endl;
//
//		throw std::runtime_error("texture file not found");
//	}
//
//	int w = 0, h = 0, channels = 0;
//
//	unsigned char* pixels =
//		stbi_load_from_file(f, &w, &h, &channels, 4);
//
//	fclose(f);
//
//	if (!pixels)
//	{
//		std::cerr << "STB error: "
//			<< stbi_failure_reason() << std::endl;
//
//		throw std::runtime_error("texture decode failed");
//	}
//
//	std::cout << "Texture loaded: "
//		<< w << "x" << h
//		<< ", channels: " << channels << std::endl;
//
//	D3D12_RESOURCE_DESC desc = {};
//	desc.MipLevels = 1;
//	desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
//	desc.Width = w;
//	desc.Height = h;
//	desc.DepthOrArraySize = 1;
//	desc.SampleDesc.Count = 1;
//	desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
//
//	Microsoft::WRL::ComPtr<ID3D12Resource> tex, upload;
//	CD3DX12_HEAP_PROPERTIES defProps(D3D12_HEAP_TYPE_DEFAULT);
//	my_device->CreateCommittedResource(&defProps, D3D12_HEAP_FLAG_NONE, &desc,
//		D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex));
//
//	const UINT64 uploadSize = GetRequiredIntermediateSize(tex.Get(), 0, 1);
//	CD3DX12_HEAP_PROPERTIES upProps(D3D12_HEAP_TYPE_UPLOAD);
//	CD3DX12_RESOURCE_DESC upDesc = CD3DX12_RESOURCE_DESC::Buffer(uploadSize);
//	my_device->CreateCommittedResource(&upProps, D3D12_HEAP_FLAG_NONE, &upDesc,
//		D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload));
//
//	D3D12_SUBRESOURCE_DATA data = {};
//	data.pData = pixels;
//	data.RowPitch = w * 4;
//	data.SlicePitch = data.RowPitch * h;
//	UpdateSubresources(m_commandList.Get(), tex.Get(), upload.Get(), 0, 0, 1, &data);
//	stbi_image_free(pixels);       // UpdateSubresources уже скопировал пиксели в upload-буфер
//
//	CD3DX12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::Transition(tex.Get(),
//		D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
//	m_commandList->ResourceBarrier(1, &barrier);
//
//	// куча устроена парами: слот 2k = текстура, слот 2k+1 = карта теней (таблица из двух дескрипторов: t0 и t1)
//	const UINT k = m_textureCount;
//
//	D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
//	srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
//	srv.Format = desc.Format;
//	srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
//	srv.Texture2D.MipLevels = 1;
//	CD3DX12_CPU_DESCRIPTOR_HANDLE texSlot(m_srvHeap->GetCPUDescriptorHandleForHeapStart(), 2 * k, m_srvInc);
//	my_device->CreateShaderResourceView(tex.Get(), &srv, texSlot);
//
//	D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
//	sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
//	sv.Format = DXGI_FORMAT_R32_FLOAT;
//	sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
//	sv.Texture2D.MipLevels = 1;
//	CD3DX12_CPU_DESCRIPTOR_HANDLE shadowSlot(m_srvHeap->GetCPUDescriptorHandleForHeapStart(), 2 * k + 1, m_srvInc);
//	my_device->CreateShaderResourceView(m_shadowMap.Get(), &sv, shadowSlot);
//
//	m_textures.push_back(tex);
//	keepAlive.push_back(upload);       // upload-буфер должен дожить до WaitforPreviousFrame()
//	return m_textureCount++;
//}
UINT Game3::LoadTextureFile(const std::wstring& path,
	std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& keepAlive,const std::wstring& mrPath)
{
	if (m_textureCount >= MaxTextures) throw std::runtime_error("too many textures");

	FILE* f = nullptr;
	_wfopen_s(&f, path.c_str(), L"rb");
	if (!f) throw std::runtime_error("texture file not found");
	int w = 0, h = 0, channels = 0;
	unsigned char* pixels = stbi_load_from_file(f, &w, &h, &channels, 4);   // всегда RGBA
	fclose(f);
	if (!pixels) throw std::runtime_error("texture decode failed");

	Microsoft::WRL::ComPtr<ID3D12Resource> tex, upload;
	CreateTextureWithMips(pixels, w, h, tex, upload);
	stbi_image_free(pixels);       // уровни уже скопированы в upload-буфер

	// куча устроена парами: слот 2k = текстура, слот 2k+1 = карта теней
	const UINT k = m_textureCount;

	D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
	srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
	srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srv.Texture2D.MipLevels = (UINT)-1;                      // все уровни, сколько есть у ресурса
	CD3DX12_CPU_DESCRIPTOR_HANDLE texSlot(
		m_srvHeap->GetCPUDescriptorHandleForHeapStart(),
		4 * k,
		m_srvInc);

	my_device->CreateShaderResourceView(tex.Get(), &srv, texSlot);

	D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
	sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	sv.Format = DXGI_FORMAT_R32_FLOAT;
	sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
	sv.Texture2DArray.MipLevels = 1;
	sv.Texture2DArray.ArraySize = NumCascades;
	sv.Texture2DArray.FirstArraySlice = 0;
	CD3DX12_CPU_DESCRIPTOR_HANDLE shadowSlot(m_srvHeap->GetCPUDescriptorHandleForHeapStart(), 4 * k + 1, m_srvInc);
	my_device->CreateShaderResourceView(m_shadowMap.Get(), &sv, shadowSlot);

	m_textures.push_back(tex);
	keepAlive.push_back(upload);
	{
		std::vector<UINT8> flat(4 * 4 * 4);
		for (size_t i = 0; i < flat.size(); i += 4) { flat[i] = 128; flat[i + 1] = 128; flat[i + 2] = 255; flat[i + 3] = 255; }
		SetNormalSlot(k, flat.data(), 4, 4, keepAlive);
	}

	if (!mrPath.empty())
	{
		FILE* mrFile = nullptr;
		_wfopen_s(&mrFile, mrPath.c_str(), L"rb");

		if (!mrFile)
			throw std::runtime_error("MR texture file not found");

		int mrW = 0, mrH = 0, mrChannels = 0;

		unsigned char* mrPixels =
			stbi_load_from_file(mrFile, &mrW, &mrH, &mrChannels, 4);

		fclose(mrFile);

		if (!mrPixels)
			throw std::runtime_error("MR texture decode failed");

		SetMRSlot(k, mrPixels, mrW, mrH, keepAlive);

		stbi_image_free(mrPixels);
	}
	else
	{
		std::vector<UINT8> white(4 * 4 * 4, 255);
		SetMRSlot(k, white.data(), 4, 4, keepAlive);
	}

	return m_textureCount++;
}
Game3::Game3(UINT width, UINT height, std::wstring name) : IDX(width, height, name), m_frameIndex(0),
m_viewport(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height)), m_scissorRect(0, 0, static_cast<LONG>(width), static_cast<LONG>(height)),
m_rtvDescriptorHeapSize(0)
{
}
static float Rnd(float a, float b)
{
	return a + (b - a) * (rand() / (float)RAND_MAX);
}

// квадрат, всегда повёрнутый к камере (billboard): углы смещаются вдоль «право» и «вверх» камеры
void Game3::AddBillboard(std::vector<Vertex>& v, DirectX::XMFLOAT3 c, float size, DirectX::XMFLOAT4 col)
{
	auto P = [&](float sx, float sy) -> DirectX::XMFLOAT3
		{
			return { c.x + (m_cam.right.x * sx + m_cam.up.x * sy) * size,
					 c.y + (m_cam.right.y * sx + m_cam.up.y * sy) * size,
					 c.z + (m_cam.right.z * sx + m_cam.up.z * sy) * size };
		};
	v.push_back({ P(-1,  1), col, {0.0f, 0.0f} });
	v.push_back({ P(1,  1), col, {1.0f, 0.0f} });
	v.push_back({ P(1, -1), col, {1.0f, 1.0f} });
	v.push_back({ P(-1,  1), col, {0.0f, 0.0f} });
	v.push_back({ P(1, -1), col, {1.0f, 1.0f} });
	v.push_back({ P(-1, -1), col, {0.0f, 1.0f} });
}

void Game3::UpdateEffects(float dt)
{
	std::vector<Vertex> fx;

	// === 1. Ореолы объектов и лампы (sequential — их мало) ===
	float pul = 1.0f + 0.12f * sinf(m_time * 4.0f);
	for (const SceneObject& o : m_objects)
		if (o.mat.glow)
			AddBillboard(fx, o.pos, o.mat.glowSize * pul,
				{ o.mat.glowColor.x, o.mat.glowColor.y, o.mat.glowColor.z, 1.0f });

	for (int i = 0; i < m_lightMapped->count; ++i)
	{
		const PointLight& L = m_lightMapped->lights[i];
		AddBillboard(fx, L.pos, 0.15f, { L.color.x, L.color.y, L.color.z, 1.0f });
	}

	// === 2. Спавн частиц (sequential — push_back в m_particles) ===
	m_spawnAccum += 120.0f * dt;
	while (m_spawnAccum >= 1.0f && m_particles.size() < MaxParticles)
	{
		m_spawnAccum -= 1.0f;
		Particle3D p;
		p.pos = { Rnd(-0.1f, 0.1f), -0.5f, Rnd(-0.1f, 0.1f) };
		p.vel = { Rnd(-0.15f, 0.15f), Rnd(0.4f, 0.9f), Rnd(-0.15f, 0.15f) };
		p.maxLife = p.life = Rnd(0.8f, 1.6f);
		p.size = Rnd(0.04f, 0.09f);
		m_particles.push_back(p);
	}
	if (m_spawnAccum > 1.0f) m_spawnAccum = 0.0f;

	// === 3. ФИЗИКА частиц (можно параллельно, если 512+) ===
	// Каждый p[i] пишется ровно одним воркером — гонки нет.
	const uint32_t pcount = (uint32_t)m_particles.size();
	const uint32_t PHYS_THRESHOLD = 512;
	const uint32_t PHYS_GRAIN = 128;

	if (m_pool && pcount >= PHYS_THRESHOLD)
	{
		m_pool->ParallelFor(pcount, PHYS_GRAIN, [&](uint32_t b, uint32_t e)
			{
				for (uint32_t i = b; i < e; ++i)
				{
					Particle3D& p = m_particles[i];
					p.life -= dt;
					p.pos.x += p.vel.x * dt;
					p.pos.y += p.vel.y * dt;
					p.pos.z += p.vel.z * dt;
				}
			});
	}
	else
	{
		for (uint32_t i = 0; i < pcount; ++i)
		{
			Particle3D& p = m_particles[i];
			p.life -= dt;
			p.pos.x += p.vel.x * dt;
			p.pos.y += p.vel.y * dt;
			p.pos.z += p.vel.z * dt;
		}
	}

	// === 4. Удаление мёртвых (sequential — swap-and-pop) ===
	for (size_t i = 0; i < m_particles.size(); )
	{
		if (m_particles[i].life <= 0.0f)
		{
			m_particles[i] = m_particles.back();
			m_particles.pop_back();
		}
		else ++i;
	}

	// === 5. Билборды (sequential — push_back в fx) ===
	for (const Particle3D& p : m_particles)
	{
		float t = p.life / p.maxLife;
		AddBillboard(fx, p.pos, p.size * (0.4f + 0.6f * t),
			{ 1.0f, 0.2f + 0.6f * t, 0.1f * t, t });
	}

	// === 6. Upload в mapped buffer (sequential — D3D12) ===
	if (fx.size() > (size_t)MaxFxQuads * 6) fx.resize((size_t)MaxFxQuads * 6);
	memcpy(m_fxMapped, fx.data(), fx.size() * sizeof(Vertex));
	m_fxVertexCount = (UINT)fx.size();
}
void Game3::OnInit()
{

	unsigned n = (std::max)(1u, std::thread::hardware_concurrency() - 1);
	m_pool = std::make_unique<ThreadPool>(n);
	LoadPipeline();
	LoadAssets();
}

void Game3::StepPhysics(float dt)
{
	const float gravity = -9.8f;
	const float meshRadius = 0.6f;

	auto radiusOf = [&](const SceneObject& o) { return meshRadius * o.scale; };
	auto invMassOf = [&](const SceneObject& o)
		{
			if (!o.dynamic) return 0.0f;
			return 1.0f / (o.scale * o.scale * o.scale);
		};
	auto boxRotation = [&](const SceneObject& o)
		{
			return DirectX::XMMatrixRotationY(o.rot.y)
				* DirectX::XMMatrixRotationX(o.rot.x)
				* DirectX::XMMatrixRotationZ(o.rot.z);
		};

	// шар s против куба box (куб считается неподвижным)
	auto collideSphereBox = [&](SceneObject& s, const SceneObject& box, DirectX::XMFLOAT3 h)
		{
			using namespace DirectX;

			const float r = radiusOf(s);

			XMMATRIX R = boxRotation(box);
			XMMATRIX Rt = XMMatrixTranspose(R);

			XMVECTOR rel = XMVectorSet(s.pos.x - box.pos.x, s.pos.y - box.pos.y, s.pos.z - box.pos.z, 0.0f);
			XMFLOAT3 l;
			XMStoreFloat3(&l, XMVector3TransformNormal(rel, Rt));

			XMFLOAT3 q = { std::clamp(l.x, -h.x, h.x), std::clamp(l.y, -h.y, h.y), std::clamp(l.z, -h.z, h.z) };
			XMFLOAT3 d = { l.x - q.x, l.y - q.y, l.z - q.z };
			float dist2 = d.x * d.x + d.y * d.y + d.z * d.z;
			if (dist2 >= r * r) return;

			XMFLOAT3 nLocal;
			float penetration;
			if (dist2 > 1e-8f)
			{
				float dist = sqrtf(dist2);
				nLocal = { d.x / dist, d.y / dist, d.z / dist };
				penetration = r - dist;
			}
			else
			{
				float px = h.x - fabsf(l.x), py = h.y - fabsf(l.y), pz = h.z - fabsf(l.z);
				if (px <= py && px <= pz) { nLocal = { l.x >= 0 ? 1.0f : -1.0f, 0.0f, 0.0f }; penetration = px + r; }
				else if (py <= pz) { nLocal = { 0.0f, l.y >= 0 ? 1.0f : -1.0f, 0.0f }; penetration = py + r; }
				else { nLocal = { 0.0f, 0.0f, l.z >= 0 ? 1.0f : -1.0f }; penetration = pz + r; }
			}

			XMFLOAT3 n;
			XMStoreFloat3(&n, XMVector3TransformNormal(XMLoadFloat3(&nLocal), R));

			const float vn = s.vel.x * n.x + s.vel.y * n.y + s.vel.z * n.z;
			if (vn < 0.0f)
			{
				const float e = (vn < -0.5f) ? s.restitution : 0.0f;
				s.vel.x -= (1.0f + e) * vn * n.x;
				s.vel.y -= (1.0f + e) * vn * n.y;
				s.vel.z -= (1.0f + e) * vn * n.z;
			}

			s.pos.x += n.x * penetration;
			s.pos.y += n.y * penetration;
			s.pos.z += n.z * penetration;
		};

	const float wall = 8.0f;
	const uint32_t objCount = (uint32_t)m_objects.size();

	// === 1. ИНТЕГРАЦИЯ + ЗЕМЛЯ (terrain) + СТЕНЫ ===
	auto integrateOne = [&](uint32_t i) {
		SceneObject& o = m_objects[i];
		if (!o.dynamic || o.asleep) return;

		o.vel.y += gravity * dt;
		o.pos.x += o.vel.x * dt;
		o.pos.y += o.vel.y * dt;
		o.pos.z += o.vel.z * dt;

		const float r = radiusOf(o);

		// ★ terrain: высота земли под шаром
		const float floorY = GroundHeight(o.pos.x, o.pos.z);

		if (o.pos.y - r < floorY)
		{
			o.pos.y = floorY + r;

			const float vyIn = o.vel.y;
			if (o.vel.y < 0.0f) o.vel.y = -o.vel.y * o.restitution;
			if (fabsf(o.vel.y) < 0.5f) o.vel.y = 0.0f;

			const float jn = (vyIn < 0.0f)
				? -vyIn * (o.vel.y > 0.0f ? 1.0f + o.restitution : 1.0f)
				: 0.0f;

			const float sp = sqrtf(o.vel.x * o.vel.x + o.vel.z * o.vel.z);
			const float dv = o.friction * jn;
			if (sp <= dv) { o.vel.x = 0.0f; o.vel.z = 0.0f; }
			else { const float k = (sp - dv) / sp; o.vel.x *= k; o.vel.z *= k; }

			// ★ скатывание по склону (только для шаров на земле)
			if (o.meshId == 1)
			{
				const float eps = 0.1f;
				float hX = GroundHeight(o.pos.x + eps, o.pos.z) - GroundHeight(o.pos.x - eps, o.pos.z);
				float hZ = GroundHeight(o.pos.x, o.pos.z + eps) - GroundHeight(o.pos.x, o.pos.z - eps);
				float slopeX = -hX / (2.0f * eps);
				float slopeZ = -hZ / (2.0f * eps);

				// g * sin(θ) ≈ g * slope (для малых углов)
				o.vel.x += slopeX * 9.8f * dt;
				o.vel.z += slopeZ * 9.8f * dt;

				// трение склона (чтобы не разгонялся бесконечно)
				o.vel.x *= (1.0f - 2.0f * dt);
				o.vel.z *= (1.0f - 2.0f * dt);
			}
		}

		auto bounce = [&](float& p, float& v, float lo, float hi)
			{
				if (p < lo) { p = lo; if (v < 0.0f) v = -v * o.restitution; }
				if (p > hi) { p = hi; if (v > 0.0f) v = -v * o.restitution; }
			};
		bounce(o.pos.x, o.vel.x, -wall + r, wall - r);
		bounce(o.pos.z, o.vel.z, -wall + r, wall - r);
		};

	if (m_pool && objCount >= 128)
	{
		m_pool->ParallelFor(objCount, 16, [&](uint32_t b, uint32_t e) {
			for (uint32_t i = b; i < e; ++i) integrateOne(i);
			});
	}
	else
	{
		for (uint32_t i = 0; i < objCount; ++i) integrateOne(i);
	}

	// === 2. ШАР-ШАР (4 итерации) ===
	for (int iter = 0; iter < 4; ++iter)
	{
		for (size_t i = 0; i < m_objects.size(); ++i)
		{
			SceneObject& a = m_objects[i];
			if (a.meshId != 1) continue;

			for (size_t j = i + 1; j < m_objects.size(); ++j)
			{
				SceneObject& b = m_objects[j];
				if (b.meshId != 1) continue;

				const float ia = invMassOf(a), ib = invMassOf(b);
				if (ia + ib == 0.0f) continue;
				if (a.asleep && b.asleep) continue;

				float dx = b.pos.x - a.pos.x;
				float dy = b.pos.y - a.pos.y;
				float dz = b.pos.z - a.pos.z;
				const float rSum = radiusOf(a) + radiusOf(b);
				float dist2 = dx * dx + dy * dy + dz * dz;
				if (dist2 >= rSum * rSum) continue;

				float dist = sqrtf(dist2);
				float nx, ny, nz;
				if (dist > 1e-5f) { nx = dx / dist; ny = dy / dist; nz = dz / dist; }
				else { nx = 0; ny = 1; nz = 0; dist = 0; }

				const float vn = (b.vel.x - a.vel.x) * nx
					+ (b.vel.y - a.vel.y) * ny
					+ (b.vel.z - a.vel.z) * nz;
				if (a.asleep != b.asleep && vn < -0.05f)
				{
					a.asleep = b.asleep = false;
					a.sleepTimer = b.sleepTimer = 0.0f;
				}
				if (vn < 0.0f)
				{
					const float e = (std::min)(a.restitution, b.restitution);
					const float jImp = -(1.0f + e) * vn / (ia + ib);
					a.vel.x -= jImp * ia * nx;  a.vel.y -= jImp * ia * ny;  a.vel.z -= jImp * ia * nz;
					b.vel.x += jImp * ib * nx;  b.vel.y += jImp * ib * ny;  b.vel.z += jImp * ib * nz;
				}

				const float slop = 0.01f, percent = 0.8f;
				const float depth = rSum - dist;
				const float corr = (std::max)(depth - slop, 0.0f) / (ia + ib) * percent;
				a.pos.x -= nx * corr * ia;  a.pos.y -= ny * corr * ia;  a.pos.z -= nz * corr * ia;
				b.pos.x += nx * corr * ib;  b.pos.y += ny * corr * ib;  b.pos.z += nz * corr * ib;
			}
		}

		// шар vs куб / OBJ
		for (SceneObject& s : m_objects)
		{
			if (s.meshId != 1 || !s.dynamic || s.asleep) continue;
			for (const SceneObject& b : m_objects)
			{
				if (b.meshId == 0)
					collideSphereBox(s, b, { 0.5f * b.scale, 0.5f * b.scale, 0.5f * b.scale });
				else if (b.meshId == 3)
					collideSphereBox(s, b, { m_modelHalf.x * b.scale, m_modelHalf.y * b.scale, m_modelHalf.z * b.scale });
			}
		}
	}

	// === 3. POST-RESOLVE: не провалиться в terrain после коллизий ===
	for (SceneObject& o : m_objects)
	{
		if (!o.dynamic) continue;
		const float r = radiusOf(o);
		const float floorY = GroundHeight(o.pos.x, o.pos.z);   // ★ terrain
		if (o.pos.y - r < floorY) o.pos.y = floorY + r;
	}

	// === 4. КАЧЕНИЕ ===
	for (SceneObject& o : m_objects)
	{
		if (!o.dynamic || o.meshId != 1) continue;

		const float r = radiusOf(o);
		const float floorY = GroundHeight(o.pos.x, o.pos.z);   // ★ terrain
		const bool onGround = (o.pos.y - r) < floorY + 0.02f;
		if (!onGround) continue;

		o.rot.x += (o.vel.z / r) * dt;
		o.rot.z -= (o.vel.x / r) * dt;
	}

	// === 5. SLEEPING ===
	const float sleepSpeed2 = 0.2f * 0.2f;
	const float sleepTime = 0.5f;

	for (SceneObject& o : m_objects)
	{
		if (!o.dynamic || o.meshId != 1 || o.asleep) continue;

		const float r = radiusOf(o);
		const float floorY = GroundHeight(o.pos.x, o.pos.z);   // ★ terrain
		const bool onGround = (o.pos.y - r) < floorY + 0.02f;
		const float v2 = o.vel.x * o.vel.x + o.vel.y * o.vel.y + o.vel.z * o.vel.z;

		if (onGround && v2 < sleepSpeed2) o.sleepTimer += dt;
		else o.sleepTimer = 0.0f;

		if (o.sleepTimer > sleepTime)
		{
			o.asleep = true;
			o.vel = { 0.0f, 0.0f, 0.0f };
		}
	}
}
void Game3::OnMouseWheel(float delta)
{
	m_cam.radius = std::clamp(m_cam.radius - delta * 0.4f, 1.5f, 15.0f);
}
Game3::SceneObject& Game3::AddObject(int mesh, DirectX::XMFLOAT3 pos, float scale)
{
	SceneObject o;
	o.meshId = mesh; o.pos = pos; o.scale = scale;
	m_objects.push_back(o);
	return m_objects.back();
}
// Простой value noise (без библиотек)
static float Hash(int x, int z, int seed)
{
	uint32_t h = (uint32_t)x * 374761393u + (uint32_t)z * 668265263u + (uint32_t)seed * 2147483647u;
	h = (h ^ (h >> 13)) * 1274126177u;
	return (h ^ (h >> 16)) / 4294967296.0f;   // 0..1
}

static float ValueNoise(float x, float z, int seed)
{
	int x0 = (int)floorf(x), z0 = (int)floorf(z);
	int x1 = x0 + 1, z1 = z0 + 1;
	float fx = x - x0, fz = z - z0;
	float sx = fx * fx * (3.0f - 2.0f * fx);   // smoothstep
	float sz = fz * fz * (3.0f - 2.0f * fz);

	float a = Hash(x0, z0, seed);
	float b = Hash(x1, z0, seed);
	float c = Hash(x0, z1, seed);
	float d = Hash(x1, z1, seed);

	return (a * (1 - sx) + b * sx) * (1 - sz) + (c * (1 - sx) + d * sx) * sz;
}

// Fractal Brownian Motion — несколько октав
static float FBM(float x, float z, int seed, int octaves = 4)
{
	float sum = 0.0f, amp = 1.0f, freq = 1.0f, norm = 0.0f;
	for (int i = 0; i < octaves; ++i) {
		sum += ValueNoise(x * freq, z * freq, seed + i * 100) * amp;
		norm += amp;
		amp *= 0.5f;
		freq *= 2.0f;
	}
	return sum / norm;
}
void Game3::OnUpdate()
{
	using namespace DirectX;
	using clock = std::chrono::steady_clock;
	auto now = clock::now();
	if (!m_timeInit) { m_lastTime = now; m_timeInit = true; }
	float frameTime = std::chrono::duration<float>(now - m_lastTime).count();
	m_lastTime = now;
	frameTime = (std::min)(frameTime, 0.1f);   // защита: после паузы не делать сотни шагов
	const float dt = frameTime;              // реальное время кадра
	m_time += dt;

	if (m_stampCount > 1 && m_tsFreq)
	{
		UINT64* t = nullptr;
		D3D12_RANGE rr = { 0, m_stampCount * sizeof(UINT64) };
		if (SUCCEEDED(m_qRead->Map(0, &rr, reinterpret_cast<void**>(&t))))
		{
			for (UINT i = 1; i < m_stampCount; ++i)
			{
				float ms = float(t[i] - t[i - 1]) * 1000.0f / float(m_tsFreq);
				m_passMs[i] = m_passMs[i] * 0.9f + ms * 0.1f;   // сглаживание
			}
			D3D12_RANGE none = { 0, 0 };
			m_qRead->Unmap(0, &none);
		}
	}

	m_fpsAccum += dt; ++m_fpsFrames;
	if (m_fpsAccum >= 0.5f)
	{
		char buf[512] = {}; int n = 0;
		n += sprintf_s(buf + n, sizeof(buf) - n, "FPS: %.0f | ", m_fpsFrames / m_fpsAccum);
		for (UINT i = 1; i < m_stampCount; ++i)
		{
			n += sprintf_s(buf + n, sizeof(buf) - n, "%s: %.2fms  ", m_passName[i], m_passMs[i]);
		}
		SetWindowTextA(Window::GetHwnd(), buf);
		m_fpsAccum = 0.0f; m_fpsFrames = 0;
	}

	// --- лампы ---
	m_lightMapped->ambient = { 0.08f, 0.08f, 0.1f, 1.0f };
	m_lightMapped->count = 3;
	float t = m_time;
	m_lightMapped->lights[0] = { { 2.0f * cosf(t),         0.5f, 2.0f * sinf(t)         }, 5.0f, { 1.0f, 0.1f, 0.1f }, 2.0f };
	m_lightMapped->lights[1] = { { 2.0f * cosf(t + 2.09f), 0.5f, 2.0f * sinf(t + 2.09f) }, 5.0f, { 0.1f, 1.0f, 0.1f }, 2.0f };
	m_lightMapped->lights[2] = { { 2.0f * cosf(t + 4.19f), 0.5f, 2.0f * sinf(t + 4.19f) }, 5.0f, { 0.2f, 0.4f, 1.0f }, 2.0f };

	// --- ввод ---
	bool focused = (GetForegroundWindow() == Window::GetHwnd());
	bool down = focused && (GetAsyncKeyState(VK_LBUTTON) & 0x8000);
	POINT pt;
	GetCursorPos(&pt);
	if (down)
	{
		if (m_dragging)
		{
			m_cam.yaw -= (pt.x - m_lastMouse.x) * 0.005f;
			m_cam.pitch += (pt.y - m_lastMouse.y) * 0.005f;
			m_cam.pitch = std::clamp(m_cam.pitch, -1.5f, 1.5f);
		}
		m_dragging = true;
		
	}
	else m_dragging = false;
	m_lastMouse = pt;

	if (focused)
	{
		if (GetAsyncKeyState(VK_UP) & 0x8000)   m_cam.radius -= 0.05f;
		if (GetAsyncKeyState(VK_DOWN) & 0x8000) m_cam.radius += 0.05f;
		m_cam.radius = std::clamp(m_cam.radius, 1.5f, 15.0f);
	}

	// --- камера ---
	UpdateController(dt, focused);

	if (!m_foxes.empty()) {
		const SceneObject& me = m_objects[m_foxes[m_ctl.foxIndex].sceneObj];
		float k = (std::min)(1.0f, 8.0f * dt);
		m_cam.target.x += (me.pos.x - m_cam.target.x) * k;
		m_cam.target.y += (me.pos.y + 0.5f - m_cam.target.y) * k;
		m_cam.target.z += (me.pos.z - m_cam.target.z) * k;
	}

	m_cam.Update((float)m_weight / (float)m_height);
	m_ssaoCBMapped->viewRight = { m_cam.right.x, m_cam.right.y, m_cam.right.z, 0 };
	m_ssaoCBMapped->viewUp = { m_cam.up.x, m_cam.up.y, m_cam.up.z, 0 };
	m_ssaoCBMapped->viewFwd = { m_cam.view._13, m_cam.view._23, m_cam.view._33, 0 };
	m_ssaoCBMapped->proj = { m_cam.proj._11, m_cam.proj._22, m_ssaoRadius, m_ssaoBias };
	XMMATRIX view = XMLoadFloat4x4(&m_cam.view);
	XMMATRIX proj = XMLoadFloat4x4(&m_cam.proj);

	m_constants.camPos = { m_cam.position.x, m_cam.position.y, m_cam.position.z, 1.0f };
	XMFLOAT4 frustumPlanes[6];
	{
		XMMATRIX vp = view * proj;
		XMFLOAT4X4 m; XMStoreFloat4x4(&m, vp);

		frustumPlanes[0] = { m._14 + m._11, m._24 + m._21, m._34 + m._31, m._44 + m._41 }; // left
		frustumPlanes[1] = { m._14 - m._11, m._24 - m._21, m._34 - m._31, m._44 - m._41 }; // right
		frustumPlanes[2] = { m._14 + m._12, m._24 + m._22, m._34 + m._32, m._44 + m._42 }; // bottom
		frustumPlanes[3] = { m._14 - m._12, m._24 - m._22, m._34 - m._32, m._44 - m._42 }; // top
		frustumPlanes[4] = { m._14 + m._13, m._24 + m._23, m._34 + m._33, m._44 + m._43 }; // near
		frustumPlanes[5] = { m._14 - m._13, m._24 - m._23, m._34 - m._33, m._44 - m._43 }; // far

		for (int p = 0; p < 6; ++p) {
			float len = sqrtf(frustumPlanes[p].x * frustumPlanes[p].x
				+ frustumPlanes[p].y * frustumPlanes[p].y
				+ frustumPlanes[p].z * frustumPlanes[p].z);
			frustumPlanes[p].x /= len;
			frustumPlanes[p].y /= len;
			frustumPlanes[p].z /= len;
			frustumPlanes[p].w /= len;
		}
	}
	XMStoreFloat4x4(&m_viewProj, XMMatrixTranspose(view * proj));
	XMStoreFloat4x4(&m_invViewProj, XMMatrixTranspose(XMMatrixInverse(nullptr, view * proj)));

	// --- физика и вращение ---

	bool f5 = focused && (GetAsyncKeyState(VK_F5) & 0x8000);
	if (f5 && !m_f5Was) ReloadShaders();
	m_f5Was = f5;

	bool f4 = focused && (GetAsyncKeyState(VK_F4) & 0x8000);
	if (f4 && !m_f4Was) m_debugCascades = !m_debugCascades;
	m_f4Was = f4;
	m_constants.pad = m_debugCascades ? 1.0f : 0.0f;

	m_dbg.clear();
	bool f3 = focused && (GetAsyncKeyState(VK_F3) & 0x8000);
	if (f3 && !m_f3Was) m_dbgOn = !m_dbgOn;
	m_f3Was = f3;

	bool f6 = focused && (GetAsyncKeyState(VK_F6) & 0x8000);
	static bool f6Was = false;
	if (f6 && !f6Was && m_hasSkin) {
		AddFox({ Rnd(-3.0f, 3.0f), -1.0f, Rnd(-3.0f, 3.0f) }, 0.01f);
	}
	f6Was = f6;

	bool f7 = focused && (GetAsyncKeyState(VK_F7) & 0x8000);
	static bool f7Was = false;
	if (f7 && !f7Was && !m_foxes.empty()) {
		int so = m_foxes.back().sceneObj;
		m_foxes.pop_back();
		m_objects.erase(m_objects.begin() + so);
		for (auto& fx : m_foxes) if (fx.sceneObj > so) fx.sceneObj--;
	}
	f7Was = f7;

	bool space = (GetAsyncKeyState(VK_SPACE) & 0x8000) != 0;   // без focused
	if (space && !m_spaceWas)
	{
		OutputDebugStringA("SPAWN\n");
		auto& o = AddObject(1, { Rnd(-2.0f, 2.0f), 2.0f, Rnd(-2.0f, 2.0f) }, Rnd(0.4f, 1.0f));
		o.dynamic = true;
		o.restitution = Rnd(0.3f, 0.8f);
		o.vel = { Rnd(-1.0f, 1.0f), 0.0f, Rnd(-1.0f, 1.0f) };
	}
	m_spaceWas = space;
	const bool moving = (GetAsyncKeyState('W') & 0x8000) != 0;
	const bool run = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;

	static bool tabWas = false;
	bool tab = (GetAsyncKeyState(VK_TAB) & 0x8000) != 0;
	if (tab && !tabWas)
		m_ctl.foxIndex = (m_ctl.foxIndex + 1) % (int)m_foxes.size();
	tabWas = tab;

	const float fixedDt = 1.0f / 60.0f;
	m_physAccum += dt;
	while (m_physAccum >= fixedDt)
	{
		StepPhysics(fixedDt);
		m_physAccum -= fixedDt;
	}
	for (SceneObject& o : m_objects)
	{
		o.rot.x += o.rotSpeed.x * dt;
		o.rot.y += o.rotSpeed.y * dt;
		o.rot.z += o.rotSpeed.z * dt;
	}
	const float gravity = -9.8f;
	for (FoxInstance& fox : m_foxes)
	{
		SceneObject& o = m_objects[fox.sceneObj];
		float ground = GroundHeight(o.pos.x, o.pos.z);

		// выше земли → начинаем падать (откуда бы лиса ни появилась)
		if (!fox.falling && o.pos.y > ground + 0.01f)
		{
			fox.falling = true;
			o.vel.y = 0.0f;
		}

		if (!fox.falling)
		{
			o.pos.y = ground;          // стоит на земле, в т.ч. если оказалась внутри холма
			continue;
		}

		o.vel.y += gravity * dt;
		o.pos.y += o.vel.y * dt;

		if (o.pos.y <= ground)
		{
			o.pos.y = ground;
			if (o.vel.y < -3.0f) o.vel.y *= -0.2f;
			else { o.vel.y = 0.0f; fox.falling = false; }
		}
	}
	// --- солнце ---
// --- солнце + каскады ---
	XMVECTOR ldir = XMVector3Normalize(XMLoadFloat3(&m_sun.dir));
	m_constants.lightDir = { m_sun.dir.x, m_sun.dir.y, m_sun.dir.z, 0.0f };

	const float camNear = 0.1f;
	const float shadowFar = 30.0f;
	const float lambda = 0.7f;

	float prev = camNear;
	for (UINT c = 0; c < NumCascades; ++c)
	{
		float p = float(c + 1) / NumCascades;
		float lin = camNear + (shadowFar - camNear) * p;
		float lg = camNear * powf(shadowFar / camNear, p);
		m_cascadeSplit[c] = lambda * lg + (1.0f - lambda) * lin;
	}

	XMMATRIX invViewProj = XMMatrixInverse(nullptr, view * proj);
	XMVECTOR camPos = XMMatrixInverse(nullptr, view).r[3];

	prev = camNear;
	for (UINT c = 0; c < NumCascades; ++c)
	{
		float zN = prev;
		float zF = m_cascadeSplit[c];

		XMVECTOR corners[8];
		int idx = 0;
		for (int zi = 0; zi < 2; ++zi)
		{
			float depth = zi ? zF : zN;
			for (int yi = 0; yi < 2; ++yi)
			{
				for (int xi = 0; xi < 2; ++xi)
				{
					// NDC-угол на ближней плоскости (z=0 для LH проекции)
					XMVECTOR ndc = XMVectorSet(xi ? 1.f : -1.f, yi ? 1.f : -1.f, 0.0f, 1.0f);
					XMVECTOR nearWorld = XMVector3TransformCoord(ndc, invViewProj);
					XMVECTOR rayDir = XMVector3Normalize(nearWorld - camPos);
					// Точка на луче на расстоянии `depth` от камеры (по view-depth)
					// Т.к. view-depth линеен вдоль луча, camPos + rayDir * depth / dot(rayDir, forward)
					// Но проще: используем проекцию на forward
					XMVECTOR forward = XMVector3Normalize(XMVector3TransformNormal(XMVectorSet(0, 0, 1, 0), XMMatrixInverse(nullptr, view)));
					float cosA = XMVectorGetX(XMVector3Dot(rayDir, forward));
					corners[idx++] = camPos + rayDir * (depth / cosA);
				}
			}
		}

		XMVECTOR center = XMVectorZero();
		for (int k = 0; k < 8; ++k) center += corners[k];
		center /= 8.0f;

		float radius = 0.0f;
		for (int k = 0; k < 8; ++k)
			radius = (std::max)(radius, XMVectorGetX(XMVector3Length(corners[k] - center)));
		radius = ceilf(radius * 16.0f) / 16.0f;

		// Снап к сетке текселей — убирает мерцание краёв при движении камеры
		XMMATRIX lv0 = XMMatrixLookAtLH(center - ldir * 50.0f, center, XMVectorSet(0, 1, 0, 0));
		XMVECTOR cLS = XMVector3TransformCoord(center, lv0);
		float texel = (2.0f * radius) / CascadeSize;
		cLS = XMVectorSet(
			floorf(XMVectorGetX(cLS) / texel) * texel,
			floorf(XMVectorGetY(cLS) / texel) * texel,
			XMVectorGetZ(cLS), 1.0f);
		XMVECTOR centerSnapped = XMVector3TransformCoord(cLS, XMMatrixInverse(nullptr, lv0));

		XMMATRIX lview = XMMatrixLookAtLH(centerSnapped - ldir * 50.0f, centerSnapped, XMVectorSet(0, 1, 0, 0));
		XMMATRIX lproj = XMMatrixOrthographicOffCenterLH(-radius, radius, -radius, radius, 0.1f, 100.0f);
		XMMATRIX lvp = lview * lproj;

		XMStoreFloat4x4(&m_lightMapped->lightVP[c], XMMatrixTranspose(lvp));

		prev = m_cascadeSplit[c];
	}

	m_lightMapped->splits = { m_cascadeSplit[0], m_cascadeSplit[1], m_cascadeSplit[2], 0.0f };

	// Больше нет единого lview/lproj для теней!
	// Но lview/lproj ещё нужны в цикле ниже — там мы умножим model * lvp для каждой каскад, а не model * lview * lproj.


	// --- матрицы объектов ---
			// Лямбда-функция для луча вниз
	auto RaycastFloor = [](XMVECTOR origin, float floorY, XMVECTOR& hitPoint) -> bool {
		float oy = XMVectorGetY(origin);
		if (oy <= floorY) return false;
		hitPoint = XMVectorSet(XMVectorGetX(origin), floorY, XMVectorGetZ(origin), 1.0f);
		return true;
		};
	// --- матрицы объектов ---
	// --- матрицы объектов ---
		// --- матрицы объектов ---
	// --- матрицы объектов ---
	if (!m_foxes.empty())
	{
		// 1. Модельные матрицы лис (main thread)
		std::vector<XMMATRIX> foxModels(m_foxes.size());
		for (size_t i = 0; i < m_foxes.size(); ++i) {
			const SceneObject& o = m_objects[m_foxes[i].sceneObj];
			foxModels[i] = XMMatrixScaling(o.scale, o.scale, o.scale)
				* XMMatrixRotationY(o.rot.y) * XMMatrixRotationX(o.rot.x) * XMMatrixRotationZ(o.rot.z)
				* XMMatrixTranslation(o.pos.x, o.pos.y, o.pos.z);
		}

		// 2. ParallelFor по лисам
		const uint32_t foxCount = (uint32_t)m_foxes.size();
		auto processFox = [&](uint32_t idx) {
			UpdateFox(m_foxes[idx], foxModels[idx], dt, moving && !m_foxes[idx].falling, run);  // ← run, а не focused
			};

		if (m_pool && foxCount >= 2) {
			m_pool->ParallelFor(foxCount, 1, [&](uint32_t b, uint32_t e) {
				for (uint32_t i = b; i < e; ++i) processFox(i);
				});
		}
		else {
			for (uint32_t i = 0; i < foxCount; ++i) processFox(i);
		}



		// 3. Debug F3 — скелеты всех лис
		if (m_dbgOn) {
			for (size_t fi = 0; fi < m_foxes.size(); ++fi) {
				auto& fox = m_foxes[fi];
				std::vector<XMMATRIX> Gf;
				ComputeGlobals(m_skinModel, fox.pose, Gf);
				XMMATRIX M = foxModels[fi];
				auto W = [&](XMVECTOR v) { XMFLOAT3 r; XMStoreFloat3(&r, XMVector3TransformCoord(v, M)); return r; };

				for (size_t i = 0; i < m_skinModel.bones.size(); ++i) {
					int p = m_skinModel.bones[i].parent;
					if (p >= 0) DbgLine(W(Gf[p].r[3]), W(Gf[i].r[3]), { 1, 1, 0, 1 });
				}
				for (const IKChain* c : { &fox.ikLegL, &fox.ikLegR, &fox.ikLegFront })
					if (c->end >= 0) {
						XMFLOAT3 t = W(XMLoadFloat3(&c->target));
						DbgCross(t, 0.05f, { 1, 0, 0, 1 });
						DbgLine(W(Gf[c->end].r[3]), t, { 1, 0.4f, 0, 1 });
					}
			}
		}
	}


	/*XMMATRIX lvpArr[NumCascades];
	for (UINT c = 0; c < NumCascades; ++c)
		lvpArr[c] = XMMatrixTranspose(XMLoadFloat4x4(&m_lightMapped->lightVP[c]));

	for (SceneObject& o : m_objects)
	{
		XMMATRIX model = XMMatrixScaling(o.scale, o.scale, o.scale)
			* XMMatrixRotationY(o.rot.y)
			* XMMatrixRotationX(o.rot.x)
			* XMMatrixRotationZ(o.rot.z)
			* XMMatrixTranslation(o.pos.x, o.pos.y, o.pos.z);

		XMStoreFloat4x4(&o.mvp, XMMatrixTranspose(model * view * proj));
		XMStoreFloat4x4(&o.world, XMMatrixTranspose(model));
		for (UINT c = 0; c < NumCascades; ++c)
			XMStoreFloat4x4(&o.lightMvpC[c], XMMatrixTranspose(model * lvpArr[c]));
	}*/

	if (m_pool)
	{
		m_pool->ParallelFor((uint32_t)m_objects.size(), 16, [&](uint32_t b, uint32_t e) {
			for (uint32_t i = b; i < e; ++i) {
				SceneObject& o = m_objects[i];
				float r;
				if (o.meshId == 100)       r = o.scale * 300.0f;           // лиса
				else if (o.meshId == 10)   r = TerrainWorldSize * 0.707f;   // terrain — всегда видим
				else if (o.meshId == 1)    r = o.scale * 1.0f;
				else if (o.meshId == 3)    r = o.scale * 2.0f;
				else                       r = o.scale * 1.732f;
				bool vis = true;
				for (int p = 0; p < 6; ++p) {
					float d = frustumPlanes[p].x * o.pos.x
						+ frustumPlanes[p].y * o.pos.y
						+ frustumPlanes[p].z * o.pos.z
						+ frustumPlanes[p].w;
					if (d < -r) { vis = false; break; }
				}
				o.visible = vis;
			}
			});
	}
	else
	{
		for (SceneObject& o : m_objects) {
			float r;
			if (o.meshId == 100)       r = o.scale * 300.0f;           // лиса
			else if (o.meshId == 10)   r = TerrainWorldSize * 0.707f;   // terrain — всегда видим
			else if (o.meshId == 1)    r = o.scale * 1.0f;
			else if (o.meshId == 3)    r = o.scale * 2.0f;
			else                       r = o.scale * 1.732f;
			o.visible = true;
			for (int p = 0; p < 6; ++p) {
				float d = frustumPlanes[p].x * o.pos.x
					+ frustumPlanes[p].y * o.pos.y
					+ frustumPlanes[p].z * o.pos.z
					+ frustumPlanes[p].w;
				if (d < -r) { o.visible = false; break; }
			}
		}
	}


	XMMATRIX lvpArr[NumCascades];
	for (UINT c = 0; c < NumCascades; ++c)
		lvpArr[c] = XMMatrixTranspose(XMLoadFloat4x4(&m_lightMapped->lightVP[c]));

	XMFLOAT4X4 viewF, projF;
	XMStoreFloat4x4(&viewF, view);
	XMStoreFloat4x4(&projF, proj);
	if (m_pool)
		m_pool->ParallelFor((uint32_t)m_objects.size(), 8, [&](uint32_t b, uint32_t e)
			{
				XMMATRIX V = XMLoadFloat4x4(&viewF);
				XMMATRIX P = XMLoadFloat4x4(&projF);

				for (uint32_t i = b; i < e; ++i)
				{
					SceneObject& o = m_objects[i];
					XMMATRIX m = XMMatrixScaling(o.scale, o.scale, o.scale)
						* XMMatrixRotationY(o.rot.y)
						* XMMatrixRotationX(o.rot.x)
						* XMMatrixRotationZ(o.rot.z)
						* XMMatrixTranslation(o.pos.x, o.pos.y, o.pos.z);

					XMStoreFloat4x4(&o.mvp, XMMatrixTranspose(m * V * P));
					XMStoreFloat4x4(&o.world, XMMatrixTranspose(m));

					for (UINT c = 0; c < NumCascades; ++c)
						XMStoreFloat4x4(&o.lightMvpC[c], XMMatrixTranspose(m * lvpArr[c]));
				}
			});
	else
	{
		for (uint32_t i = 0; i < (uint32_t)m_objects.size(); ++i)
		{
			SceneObject& o = m_objects[i];
			XMMATRIX m = XMMatrixScaling(o.scale, o.scale, o.scale)
				* XMMatrixRotationY(o.rot.y) * XMMatrixRotationX(o.rot.x)
				* XMMatrixRotationZ(o.rot.z)
				* XMMatrixTranslation(o.pos.x, o.pos.y, o.pos.z);
			XMStoreFloat4x4(&o.mvp, XMMatrixTranspose(m * view * proj));
			XMStoreFloat4x4(&o.world, XMMatrixTranspose(m));
			for (UINT c = 0; c < NumCascades; ++c)
				XMStoreFloat4x4(&o.lightMvpC[c], XMMatrixTranspose(m * lvpArr[c]));
		}
	}

	m_dbgCount = m_dbgOn ? (UINT)(std::min)(m_dbg.size(), (size_t)MaxDbgVerts) : 0;
	if (m_dbgCount) memcpy(m_dbgMapped, m_dbg.data(), m_dbgCount * sizeof(DbgVertex));

	uint32_t visibleCount = 0;
	for (size_t i = 0; i < m_foxes.size(); ++i) {
		const FoxInstance& fox = m_foxes[i];
		const SceneObject& obj = m_objects[fox.sceneObj];
		if (!obj.visible) continue;

		FoxInstanceGPU& gpu = m_foxInstanceMapped[visibleCount];
		gpu.mvp = obj.mvp;
		gpu.world = obj.world;
		for (UINT c = 0; c < NumCascades; ++c)
			gpu.lightMvp[c] = obj.lightMvpC[c];
		gpu.material = { obj.mat.metallic, obj.mat.roughness, 0, 0 };
		gpu.boneRange = { (float)fox.boneOffset, (float)MaxBones, 0, 0 };
		++visibleCount;
	}

	m_visibleFoxCount = visibleCount;   // сохранить для PopulateCommandList

	UpdateEffects(dt);
}


void Game3::OnRender()
{
	PopulateCommandList();
	//2 вариант он создвет отдельный cmd list
	/*PollAsyncTextures();*/
	ID3D12CommandList* ppCommandLists[] = { m_commandList.Get() };
	m_commandQueue->ExecuteCommandLists(_countof(ppCommandLists), ppCommandLists);

	m_swapChain->Present(1, 0);

	WaitforPreviousFrame();

	if (m_stampCount > 1 && m_tsFreq) {
		UINT64* t = nullptr;
		D3D12_RANGE rr = { 0, m_stampCount * sizeof(UINT64) };
		if (SUCCEEDED(m_qRead->Map(0, &rr, reinterpret_cast<void**>(&t)))) {
			for (UINT i = 1; i < m_stampCount; ++i) {
				float ms = float(t[i] - t[i - 1]) * 1000.0f / float(m_tsFreq);
				m_passMs[i] = m_passMs[i] * 0.9f + ms * 0.1f;
			}
			D3D12_RANGE none = { 0, 0 };
			m_qRead->Unmap(0, &none);
		}
	}
}

void Game3::OnDestroy()
{
	WaitforPreviousFrame();
	m_pool.reset();
	m_pendingTextures.clear();
	m_asyncUploadKeep.clear();
	if (m_foxInstanceMapped && m_foxInstanceBuf) {
		m_foxInstanceBuf->Unmap(0, nullptr);
		m_foxInstanceMapped = nullptr;
	}
	if (m_allFoxBonesMapped && m_allFoxBonesBuf) {
		m_allFoxBonesBuf->Unmap(0, nullptr);
		m_allFoxBonesMapped = nullptr;
	}
	m_foxes.clear();

	if (m_fenceEvent) CloseHandle(m_fenceEvent);
}



void Game3::LoadPipeline()
{
	UINT dxgiFactoryFlags = 0;

#if defined(_DEBUG)
	{
		Microsoft::WRL::ComPtr<ID3D12Debug> debugControler;
		if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugControler))))
		{
			debugControler->EnableDebugLayer();
			dxgiFactoryFlags = DXGI_CREATE_FACTORY_DEBUG;
		}
	}
#endif

	Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
	CreateDXGIFactory2(dxgiFactoryFlags, IID_PPV_ARGS(&factory));

	if (m_useWarpAdapter)
	{
		Microsoft::WRL::ComPtr<IDXGIAdapter> warpAdapter;
		factory->EnumWarpAdapter(IID_PPV_ARGS(&warpAdapter));
		D3D12CreateDevice(warpAdapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&my_device));
	}
	else
	{
		Microsoft::WRL::ComPtr<IDXGIAdapter1> hardwarweAdapter;
		GetHardwareAdapter(factory.Get(), &hardwarweAdapter);
		D3D12CreateDevice(hardwarweAdapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&my_device));
	}
	//Command Queue
	D3D12_COMMAND_QUEUE_DESC queueDescriptor = {};
	queueDescriptor.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
	queueDescriptor.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
	my_device->CreateCommandQueue(&queueDescriptor, IID_PPV_ARGS(&m_commandQueue));

	//Swap Chain
	DXGI_SWAP_CHAIN_DESC1 swapChainDescriptor = {};
	swapChainDescriptor.BufferCount = FrameCount;
	swapChainDescriptor.Width = m_weight;
	swapChainDescriptor.Height = m_height;
	swapChainDescriptor.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	swapChainDescriptor.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	swapChainDescriptor.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	swapChainDescriptor.SampleDesc.Count = 1;

	Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain;
	factory->CreateSwapChainForHwnd(m_commandQueue.Get(), Window::GetHwnd(), &swapChainDescriptor,
		nullptr,
		nullptr,
		&swapChain);

	factory->MakeWindowAssociation(Window::GetHwnd(), DXGI_MWA_NO_ALT_ENTER);
	swapChain.As(&m_swapChain);

	m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();

	{
		D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDescriptor = {};
		rtvHeapDescriptor.NumDescriptors = FrameCount;
		rtvHeapDescriptor.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
		rtvHeapDescriptor.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
		my_device->CreateDescriptorHeap(&rtvHeapDescriptor, IID_PPV_ARGS(&m_rtvHeap));

		m_rtvDescriptorHeapSize = my_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

	}
	{
		CD3DX12_CPU_DESCRIPTOR_HANDLE rtvHandle(
			m_rtvHeap->GetCPUDescriptorHandleForHeapStart());

		D3D12_RENDER_TARGET_VIEW_DESC bv = {};
		bv.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
		bv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
		bv.Texture2D.MipSlice = 0;
		bv.Texture2D.PlaneSlice = 0;

		for (UINT frame = 0; frame < FrameCount; frame++)
		{
			m_swapChain->GetBuffer(
				frame,
				IID_PPV_ARGS(&m_renderTargets[frame]));

			my_device->CreateRenderTargetView(
				m_renderTargets[frame].Get(),
				&bv,
				rtvHandle);

			rtvHandle.Offset(1, m_rtvDescriptorHeapSize);
		}
	}
	{
		D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc = {};
		dsvHeapDesc.NumDescriptors = 1;
		dsvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
		my_device->CreateDescriptorHeap(&dsvHeapDesc, IID_PPV_ARGS(&m_dsvHeap));

		D3D12_CLEAR_VALUE clearValue = {};
		clearValue.Format = DXGI_FORMAT_D32_FLOAT;
		clearValue.DepthStencil.Depth = 1.0f;

		CD3DX12_HEAP_PROPERTIES depthHeapProps(D3D12_HEAP_TYPE_DEFAULT);
		CD3DX12_RESOURCE_DESC depthDesc = CD3DX12_RESOURCE_DESC::Tex2D(
			DXGI_FORMAT_D32_FLOAT, m_weight, m_height, 1, 1, MsaaSamples, 0,   // <-- сэмплы
			D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
		my_device->CreateCommittedResource(&depthHeapProps, D3D12_HEAP_FLAG_NONE, &depthDesc,
			D3D12_RESOURCE_STATE_DEPTH_WRITE, &clearValue, IID_PPV_ARGS(&m_depthBuffer));

		D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
		dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
		dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DMS;               // <-- MS
		my_device->CreateDepthStencilView(m_depthBuffer.Get(), &dsvDesc,
			m_dsvHeap->GetCPUDescriptorHandleForHeapStart());
	}
	{
		D3D12_CLEAR_VALUE cv = {};
		cv.Format = HdrFormat;
		cv.Color[0] = 0.01f; cv.Color[1] = 0.01f; cv.Color[2] = 0.01f; cv.Color[3] = 1.0f;   // линейный тёмный фон

		CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_DEFAULT);
		CD3DX12_RESOURCE_DESC rd = CD3DX12_RESOURCE_DESC::Tex2D(
			HdrFormat, m_weight, m_height, 1, 1, MsaaSamples, 0,
			D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
		my_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
			D3D12_RESOURCE_STATE_RENDER_TARGET, &cv, IID_PPV_ARGS(&m_msaaRT));

		D3D12_DESCRIPTOR_HEAP_DESC rh = {};
		rh.NumDescriptors = 1;
		rh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
		my_device->CreateDescriptorHeap(&rh, IID_PPV_ARGS(&m_msaaRtvHeap));

		D3D12_RENDER_TARGET_VIEW_DESC rv = {};
		rv.Format = HdrFormat;
		rv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMS;
		my_device->CreateRenderTargetView(m_msaaRT.Get(), &rv, m_msaaRtvHeap->GetCPUDescriptorHandleForHeapStart());
	}
	{
		CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_DEFAULT);
		CD3DX12_RESOURCE_DESC rd = CD3DX12_RESOURCE_DESC::Tex2D(
			HdrFormat, m_weight, m_height, 1, 1, 1, 0, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
		my_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
			D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&m_hdrResolved));

		D3D12_DESCRIPTOR_HEAP_DESC sh = {};
		sh.NumDescriptors = 1 + 2 * BloomLevels;
		sh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		sh.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		my_device->CreateDescriptorHeap(&sh, IID_PPV_ARGS(&m_postSrvHeap));

		D3D12_DESCRIPTOR_HEAP_DESC rh = {};
		rh.NumDescriptors = 2 * BloomLevels;
		rh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
		my_device->CreateDescriptorHeap(&rh, IID_PPV_ARGS(&m_bloomRtvHeap));

		const UINT sInc = my_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		const UINT rInc = my_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

		D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
		sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		sv.Format = HdrFormat;
		sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		sv.Texture2D.MipLevels = 1;

		auto srvAt = [&](ID3D12Resource* r, UINT slot)
			{
				CD3DX12_CPU_DESCRIPTOR_HANDLE h(m_postSrvHeap->GetCPUDescriptorHandleForHeapStart(), slot, sInc);
				my_device->CreateShaderResourceView(r, &sv, h);
			};
		auto rtvAt = [&](ID3D12Resource* r, UINT slot)
			{
				CD3DX12_CPU_DESCRIPTOR_HANDLE h(m_bloomRtvHeap->GetCPUDescriptorHandleForHeapStart(), slot, rInc);
				my_device->CreateRenderTargetView(r, nullptr, h);
			};

		srvAt(m_hdrResolved.Get(), 0);

		for (UINT i = 0; i < BloomLevels; ++i)
		{
			m_bloomW[i] = (std::max)(1u, (UINT)(m_weight >> (i + 1)));
			m_bloomH[i] = (std::max)(1u, (UINT)(m_height >> (i + 1)));
			CD3DX12_RESOURCE_DESC bd = CD3DX12_RESOURCE_DESC::Tex2D(
				HdrFormat, m_bloomW[i], m_bloomH[i], 1, 1, 1, 0, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
			my_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
				D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&m_bloomA[i]));
			my_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
				D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&m_bloomB[i]));
			rtvAt(m_bloomA[i].Get(), i);
			rtvAt(m_bloomB[i].Get(), BloomLevels + i);
			srvAt(m_bloomA[i].Get(), 1 + i);
			srvAt(m_bloomB[i].Get(), 1 + BloomLevels + i);
		}
	}
	my_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_commandAllocator));
}

void Game3::LoadAssets()
{
	{
		// 1. Создаём Root Parameters
		CD3DX12_DESCRIPTOR_RANGE1 range[3];
		range[0].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 4, 0, 0, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);
		range[1].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 4, 0, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);   // t4
		range[2].Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 5, 0, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);   // t5..t7 IBL

		CD3DX12_ROOT_PARAMETER1 rootParameters[8];
		rootParameters[0].InitAsConstants(48, 0, 0, D3D12_SHADER_VISIBILITY_ALL);
		rootParameters[1].InitAsDescriptorTable(1, &range[0], D3D12_SHADER_VISIBILITY_PIXEL);
		rootParameters[2].InitAsConstantBufferView(1, 0, D3D12_ROOT_DESCRIPTOR_FLAG_NONE,
			D3D12_SHADER_VISIBILITY_PIXEL);   // b1
		rootParameters[3].InitAsDescriptorTable(1, &range[1], D3D12_SHADER_VISIBILITY_PIXEL);
		rootParameters[4].InitAsDescriptorTable(1, &range[2], D3D12_SHADER_VISIBILITY_PIXEL);
		rootParameters[5].InitAsConstantBufferView(3, 0, D3D12_ROOT_DESCRIPTOR_FLAG_NONE,
			D3D12_SHADER_VISIBILITY_VERTEX);   // b3: матрицы костей
		rootParameters[6].InitAsShaderResourceView(8, 0, D3D12_ROOT_DESCRIPTOR_FLAG_NONE,
			D3D12_SHADER_VISIBILITY_VERTEX);   // t8: fox instances
		rootParameters[7].InitAsShaderResourceView(9, 0, D3D12_ROOT_DESCRIPTOR_FLAG_NONE,
			D3D12_SHADER_VISIBILITY_VERTEX);   // t9: all fox bones



		D3D12_STATIC_SAMPLER_DESC samplers[3] = {};
		samplers[0].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
		samplers[0].AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
		samplers[0].AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
		samplers[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
		samplers[0].MipLODBias = 0;
		samplers[0].MaxAnisotropy = 1;
		samplers[0].ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
		samplers[0].BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
		samplers[0].MinLOD = 0.0f;
		samplers[0].MaxLOD = D3D12_FLOAT32_MAX;
		samplers[0].ShaderRegister = 0;
		samplers[0].RegisterSpace = 0;
		samplers[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
		samplers[0].Filter = D3D12_FILTER_ANISOTROPIC;
		samplers[0].MaxAnisotropy = 8;


		samplers[1] = samplers[0];
		samplers[1].Filter = D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
		samplers[1].AddressU = samplers[1].AddressV = samplers[1].AddressW = D3D12_TEXTURE_ADDRESS_MODE_BORDER;
		samplers[1].ComparisonFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
		samplers[1].BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE;   // за пределами карты: свет
		samplers[1].ShaderRegister = 1;

		samplers[2] = samplers[0];
		samplers[2].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
		samplers[2].AddressU = samplers[2].AddressV = samplers[2].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
		samplers[2].MaxAnisotropy = 1;
		samplers[2].ShaderRegister = 2;
		// 2. Создаём описание Root Signature
		CD3DX12_VERSIONED_ROOT_SIGNATURE_DESC rootSignatureDescriptor;
		rootSignatureDescriptor.Init_1_1(_countof(rootParameters), rootParameters, 3, samplers,
			D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);

		// 3. Сериализуем Root Signature
		Microsoft::WRL::ComPtr<ID3DBlob> signature;
		Microsoft::WRL::ComPtr<ID3DBlob> error;

		HRESULT hr = D3D12SerializeVersionedRootSignature(
			&rootSignatureDescriptor,
			&signature,
			&error
		);

		if (FAILED(hr))
		{
			if (error)
				OutputDebugStringA(
					(char*)error->GetBufferPointer()
				);

			throw std::runtime_error("Root Signature serialization failed");
		}

		// 4. Создаём настоящий Root Signature
		hr = my_device->CreateRootSignature(
			0,
			signature->GetBufferPointer(),
			signature->GetBufferSize(),
			IID_PPV_ARGS(&m_rootSignature)
		);

		if (FAILED(hr))
		{
			throw std::runtime_error("Root Signature creation failed");
		}
	}
	//Create the Pipeline state :compiling and loading shaders
	{
		Microsoft::WRL::ComPtr<ID3DBlob> vertexShader;
		Microsoft::WRL::ComPtr<ID3DBlob> pixelShader;
#if  defined(_DEBUG)
		UINT compilerFlags = D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
		UINT compilerFlags = 0;
#endif
		Microsoft::WRL::ComPtr<ID3DBlob> errors;

		HRESULT hr = D3DCompileFromFile(GetAssettsFullPath(L"shaders3d.hlsl").c_str(),
			nullptr, nullptr, "VSMain", "vs_5_0", compilerFlags, 0, &vertexShader, &errors);
		if (FAILED(hr))
		{
			std::string errMsg = "VS compile failed";
			if (errors) {
				errMsg = std::string((char*)errors->GetBufferPointer()); // ← настоящая ошибка
				OutputDebugStringA(errMsg.c_str());
			}

			std::wstring werr(errMsg.begin(), errMsg.end());
			MessageBoxW(nullptr, werr.c_str(), L"Shader Compile Error", MB_OK | MB_ICONERROR);
			throw std::runtime_error("VS compile failed");
		}

		errors.Reset();
		hr = D3DCompileFromFile(GetAssettsFullPath(L"shaders3d.hlsl").c_str(),
			nullptr, nullptr, "PSMain", "ps_5_0", compilerFlags, 0, &pixelShader, &errors);
		if (FAILED(hr))
		{
			if (errors) OutputDebugStringA((char*)errors->GetBufferPointer());
			throw std::runtime_error("PS compile failed");
		}

		Microsoft::WRL::ComPtr<ID3DBlob> skyVS, skyPS;
		errors.Reset();
		hr = D3DCompileFromFile(GetAssettsFullPath(L"shaders3d.hlsl").c_str(),
			nullptr, nullptr, "VSSky", "vs_5_0", compilerFlags, 0, &skyVS, &errors);
		if (FAILED(hr)) { if (errors) OutputDebugStringA((char*)errors->GetBufferPointer()); throw std::runtime_error("Sky VS compile failed"); }

		errors.Reset();
		hr = D3DCompileFromFile(GetAssettsFullPath(L"shaders3d.hlsl").c_str(),
			nullptr, nullptr, "PSSky", "ps_5_0", compilerFlags, 0, &skyPS, &errors);
		if (FAILED(hr)) { if (errors) OutputDebugStringA((char*)errors->GetBufferPointer()); throw std::runtime_error("Sky PS compile failed"); }

		Microsoft::WRL::ComPtr<ID3DBlob> shadowVS;
		errors.Reset();
		hr = D3DCompileFromFile(GetAssettsFullPath(L"shaders3d.hlsl").c_str(),
			nullptr, nullptr, "VSShadow", "vs_5_0", compilerFlags, 0, &shadowVS, &errors);
		if (FAILED(hr)) { if (errors) OutputDebugStringA((char*)errors->GetBufferPointer()); throw std::runtime_error("Shadow VS compile failed"); }

		Microsoft::WRL::ComPtr<ID3DBlob> skinVS;
		errors.Reset();
		hr = D3DCompileFromFile(GetAssettsFullPath(L"shaders3d.hlsl").c_str(),
			nullptr, nullptr, "VSSkin", "vs_5_0", compilerFlags, 0, &skinVS, &errors);
		if (FAILED(hr)) { if (errors) OutputDebugStringA((char*)errors->GetBufferPointer()); throw std::runtime_error("Skin VS compile failed"); }

		Microsoft::WRL::ComPtr<ID3DBlob> skinShadowVS, skinPrepassVS;
		errors.Reset();
		hr = D3DCompileFromFile(GetAssettsFullPath(L"shaders3d.hlsl").c_str(), nullptr, nullptr,
			"VSSkinShadow", "vs_5_0", compilerFlags, 0, &skinShadowVS, &errors);
		if (FAILED(hr)) { if (errors) OutputDebugStringA((char*)errors->GetBufferPointer()); throw std::runtime_error("VSSkinShadow compile failed"); }
		errors.Reset();
		hr = D3DCompileFromFile(GetAssettsFullPath(L"shaders3d.hlsl").c_str(), nullptr, nullptr,
			"VSSkinPrepass", "vs_5_0", compilerFlags, 0, &skinPrepassVS, &errors);
		if (FAILED(hr)) { if (errors) OutputDebugStringA((char*)errors->GetBufferPointer()); throw std::runtime_error("VSSkinPrepass compile failed"); }

		Microsoft::WRL::ComPtr<ID3DBlob> dbgVS, dbgPS;
		errors.Reset();
		hr = D3DCompileFromFile(GetAssettsFullPath(L"shaders3d.hlsl").c_str(), nullptr, nullptr, "VSDbg", "vs_5_0", compilerFlags, 0, &dbgVS, &errors);
		if (FAILED(hr)) { if (errors) OutputDebugStringA((char*)errors->GetBufferPointer()); throw std::runtime_error("VSDbg compile failed"); }
		errors.Reset();
		hr = D3DCompileFromFile(GetAssettsFullPath(L"shaders3d.hlsl").c_str(), nullptr, nullptr, "PSDbg", "ps_5_0", compilerFlags, 0, &dbgPS, &errors);
		if (FAILED(hr)) { if (errors) OutputDebugStringA((char*)errors->GetBufferPointer()); throw std::runtime_error("PSDbg compile failed"); }
		//Vertex Input Layout
		D3D12_INPUT_ELEMENT_DESC inputElementDescription[] =
		{
		  {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,   0, 0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
	      {"COLOR",   0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,12,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
	      {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,      0,28,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
	      {"NORMAL",  0,DXGI_FORMAT_R32G32B32_FLOAT,   0,36,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
		  {"TANGENT",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,48,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
		};





		//PSD
		D3D12_GRAPHICS_PIPELINE_STATE_DESC psoDescriptor = {};
		psoDescriptor.InputLayout = { inputElementDescription, _countof(inputElementDescription) };
		psoDescriptor.pRootSignature = m_rootSignature.Get();
		psoDescriptor.VS = CD3DX12_SHADER_BYTECODE(vertexShader.Get());
		psoDescriptor.PS = CD3DX12_SHADER_BYTECODE(pixelShader.Get());
		psoDescriptor.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
		psoDescriptor.BlendState = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
		psoDescriptor.DepthStencilState.StencilEnable = FALSE;
		psoDescriptor.SampleMask = UINT_MAX;
		psoDescriptor.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		psoDescriptor.NumRenderTargets = 1;
		psoDescriptor.RTVFormats[0] = HdrFormat;
		psoDescriptor.SampleDesc.Count = MsaaSamples;
		psoDescriptor.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);   // отсечение задних граней
		psoDescriptor.DepthStencilState.DepthEnable = TRUE;
		psoDescriptor.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
		psoDescriptor.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
		psoDescriptor.DSVFormat = DXGI_FORMAT_D32_FLOAT;
		my_device->CreateGraphicsPipelineState(&psoDescriptor, IID_PPV_ARGS(&m_pipelineState));

		D3D12_GRAPHICS_PIPELINE_STATE_DESC skyDesc = psoDescriptor;
		skyDesc.InputLayout = { nullptr, 0 };
		skyDesc.VS = CD3DX12_SHADER_BYTECODE(skyVS.Get());
		skyDesc.PS = CD3DX12_SHADER_BYTECODE(skyPS.Get());
		skyDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
		skyDesc.DepthStencilState.DepthEnable = FALSE;
		skyDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
		my_device->CreateGraphicsPipelineState(&skyDesc, IID_PPV_ARGS(&m_pipelineStateSky));

		D3D12_INPUT_ELEMENT_DESC dbgLayout[] =
		{
			{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,   0, 0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
			{"COLOR",   0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,12,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
		};
		D3D12_GRAPHICS_PIPELINE_STATE_DESC dd = psoDescriptor;
		dd.InputLayout = { dbgLayout, _countof(dbgLayout) };
		dd.VS = CD3DX12_SHADER_BYTECODE(dbgVS.Get());
		dd.PS = CD3DX12_SHADER_BYTECODE(dbgPS.Get());
		dd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
		dd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
		dd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
		my_device->CreateGraphicsPipelineState(&dd, IID_PPV_ARGS(&m_psoDbg));

		{
			const UINT sz = MaxDbgVerts * sizeof(DbgVertex);
			CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_UPLOAD);
			CD3DX12_RESOURCE_DESC rd = CD3DX12_RESOURCE_DESC::Buffer(sz);
			my_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
				D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_dbgBuf));
			CD3DX12_RANGE rr(0, 0);
			m_dbgBuf->Map(0, &rr, reinterpret_cast<void**>(&m_dbgMapped));
			m_dbgView = { m_dbgBuf->GetGPUVirtualAddress(), sz, sizeof(DbgVertex) };
		}

		{
			D3D12_STATIC_SAMPLER_DESC cs = {};
			cs.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
			cs.AddressU = cs.AddressV = cs.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
			cs.MaxLOD = D3D12_FLOAT32_MAX;
			cs.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
			cs.ShaderRegister = 0;
			cs.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

			auto makeRoot = [&](UINT srvCount, Microsoft::WRL::ComPtr<ID3D12RootSignature>& out)
				{
					CD3DX12_DESCRIPTOR_RANGE1 rg;
					rg.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, srvCount, 0, 0, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);
					CD3DX12_ROOT_PARAMETER1 p[2];
					p[0].InitAsConstants(8, 2, 0, D3D12_SHADER_VISIBILITY_PIXEL);          // b2
					p[1].InitAsDescriptorTable(1, &rg, D3D12_SHADER_VISIBILITY_PIXEL);
					CD3DX12_VERSIONED_ROOT_SIGNATURE_DESC d;
					d.Init_1_1(2, p, 1, &cs, D3D12_ROOT_SIGNATURE_FLAG_NONE);
					Microsoft::WRL::ComPtr<ID3DBlob> sig, err;
					if (FAILED(D3D12SerializeVersionedRootSignature(&d, &sig, &err)))
					{
						if (err) OutputDebugStringA((char*)err->GetBufferPointer());
						throw std::runtime_error("post root serialize failed");
					}
					my_device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&out));
				};
			makeRoot(1, m_postRoot);       // t0
			makeRoot(1 + BloomLevels, m_tonemapRoot);   // t0..t4

			auto compile = [&](const char* entry, const char* target, Microsoft::WRL::ComPtr<ID3DBlob>& blob)
				{
					errors.Reset();
					HRESULT h2 = D3DCompileFromFile(GetAssettsFullPath(L"post.hlsl").c_str(),
						nullptr, nullptr, entry, target, compilerFlags, 0, &blob, &errors);
					if (FAILED(h2))
					{
						if (errors) OutputDebugStringA((char*)errors->GetBufferPointer());
						throw std::runtime_error(std::string("post compile failed: ") + entry);
					}
				};
			Microsoft::WRL::ComPtr<ID3DBlob> pvs, pBright, pBlur, pCopy, pTone;
			compile("VSFull", "vs_5_0", pvs);
			compile("PSBright", "ps_5_0", pBright);
			compile("PSBlur", "ps_5_0", pBlur);
			compile("PSCopy", "ps_5_0", pCopy);
			compile("PSTonemap", "ps_5_0", pTone);

			D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = skyDesc;      // без глубины, culling off, без input layout
			pd.VS = CD3DX12_SHADER_BYTECODE(pvs.Get());
			pd.SampleDesc.Count = 1;
			pd.DSVFormat = DXGI_FORMAT_UNKNOWN;

			pd.pRootSignature = m_postRoot.Get();
			pd.RTVFormats[0] = HdrFormat;
			pd.PS = CD3DX12_SHADER_BYTECODE(pBright.Get());
			my_device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&m_psoBright));
			pd.PS = CD3DX12_SHADER_BYTECODE(pBlur.Get());
			my_device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&m_psoBlur));
			pd.PS = CD3DX12_SHADER_BYTECODE(pCopy.Get());
			my_device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&m_psoCopy));

			pd.pRootSignature = m_tonemapRoot.Get();
			pd.RTVFormats[0] = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
			pd.PS = CD3DX12_SHADER_BYTECODE(pTone.Get());
			my_device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&m_pipelineStateTonemap));
		}

		D3D12_GRAPHICS_PIPELINE_STATE_DESC shDesc = psoDescriptor;
		shDesc.VS = CD3DX12_SHADER_BYTECODE(shadowVS.Get());
		shDesc.PS = { nullptr, 0 };
		shDesc.NumRenderTargets = 0;
		shDesc.RTVFormats[0] = DXGI_FORMAT_UNKNOWN;
		shDesc.RasterizerState.SlopeScaledDepthBias = 2.0f;   // защита от «ряби» на наклонных гранях
		shDesc.SampleDesc.Count = 1;
		my_device->CreateGraphicsPipelineState(&shDesc, IID_PPV_ARGS(&m_pipelineStateShadow));

		Microsoft::WRL::ComPtr<ID3DBlob> ppPS;
		{   // ---- prepass для SSAO ----
			
			errors.Reset();
			hr = D3DCompileFromFile(GetAssettsFullPath(L"shaders3d.hlsl").c_str(),
				nullptr, nullptr, "PSPrepass", "ps_5_0", compilerFlags, 0, &ppPS, &errors);
			if (FAILED(hr)) { if (errors) OutputDebugStringA((char*)errors->GetBufferPointer()); throw std::runtime_error("Prepass PS compile failed"); }

			D3D12_GRAPHICS_PIPELINE_STATE_DESC pp = psoDescriptor;   // ещё без правок для glow
			pp.PS = CD3DX12_SHADER_BYTECODE(ppPS.Get());
			pp.SampleDesc.Count = 1;
			pp.RTVFormats[0] = HdrFormat;
			my_device->CreateGraphicsPipelineState(&pp, IID_PPV_ARGS(&m_pipelineStatePrepass));
		}

		{   // ---- SSAO: root signature и два PSO ----
			CD3DX12_DESCRIPTOR_RANGE1 rg;
			rg.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);
			CD3DX12_ROOT_PARAMETER1 p[2];
			p[0].InitAsConstantBufferView(0, 0, D3D12_ROOT_DESCRIPTOR_FLAG_NONE, D3D12_SHADER_VISIBILITY_PIXEL);
			p[1].InitAsDescriptorTable(1, &rg, D3D12_SHADER_VISIBILITY_PIXEL);

			D3D12_STATIC_SAMPLER_DESC ps = {};
			ps.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
			ps.AddressU = ps.AddressV = ps.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
			ps.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
			ps.MaxLOD = D3D12_FLOAT32_MAX;
			ps.ShaderRegister = 0;
			ps.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

			CD3DX12_VERSIONED_ROOT_SIGNATURE_DESC d;
			d.Init_1_1(2, p, 1, &ps, D3D12_ROOT_SIGNATURE_FLAG_NONE);
			Microsoft::WRL::ComPtr<ID3DBlob> sig, err;
			if (FAILED(D3D12SerializeVersionedRootSignature(&d, &sig, &err)))
			{
				if (err) OutputDebugStringA((char*)err->GetBufferPointer());
				throw std::runtime_error("SSAO root serialize failed");
			}
			my_device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&m_ssaoRoot));

			auto comp = [&](const char* entry, const char* target, Microsoft::WRL::ComPtr<ID3DBlob>& b)
				{
					errors.Reset();
					HRESULT h2 = D3DCompileFromFile(GetAssettsFullPath(L"ssao.hlsl").c_str(),
						nullptr, nullptr, entry, target, compilerFlags, 0, &b, &errors);
					if (FAILED(h2))
					{
						if (errors) OutputDebugStringA((char*)errors->GetBufferPointer());
						throw std::runtime_error(std::string("ssao compile failed: ") + entry);
					}
				};
			Microsoft::WRL::ComPtr<ID3DBlob> svs, sps, sbp;
			comp("VSFull", "vs_5_0", svs);
			comp("PSSsao", "ps_5_0", sps);
			comp("PSSsaoBlur", "ps_5_0", sbp);

			D3D12_GRAPHICS_PIPELINE_STATE_DESC sd = skyDesc;   // без глубины, без input layout, culling off
			sd.pRootSignature = m_ssaoRoot.Get();
			sd.VS = CD3DX12_SHADER_BYTECODE(svs.Get());
			sd.SampleDesc.Count = 1;
			sd.DSVFormat = DXGI_FORMAT_UNKNOWN;
			sd.RTVFormats[0] = DXGI_FORMAT_R8_UNORM;
			sd.PS = CD3DX12_SHADER_BYTECODE(sps.Get());
			my_device->CreateGraphicsPipelineState(&sd, IID_PPV_ARGS(&m_psoSsao));
			sd.PS = CD3DX12_SHADER_BYTECODE(sbp.Get());
			my_device->CreateGraphicsPipelineState(&sd, IID_PPV_ARGS(&m_psoSsaoBlur));
		
		
			D3D12_INPUT_ELEMENT_DESC skinLayout[] =
			{
				{"POSITION",    0, DXGI_FORMAT_R32G32B32_FLOAT,    0,  0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
				{"NORMAL",      0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
				{"TEXCOORD",    0, DXGI_FORMAT_R32G32_FLOAT,       0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
				{"BLENDINDICES",0, DXGI_FORMAT_R16G16B16A16_UINT,  0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
				{"BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 40, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
			};
			D3D12_GRAPHICS_PIPELINE_STATE_DESC sk = psoDescriptor;   // копия ДО правок для glow
			sk.InputLayout = { skinLayout, _countof(skinLayout) };
			sk.VS = CD3DX12_SHADER_BYTECODE(skinVS.Get());
			my_device->CreateGraphicsPipelineState(&sk, IID_PPV_ARGS(&m_psoSkin));

			D3D12_GRAPHICS_PIPELINE_STATE_DESC sks = shDesc;
			sks.InputLayout = { skinLayout, _countof(skinLayout) };
			sks.VS = CD3DX12_SHADER_BYTECODE(skinShadowVS.Get());
			my_device->CreateGraphicsPipelineState(&sks, IID_PPV_ARGS(&m_psoSkinShadow));

			// prepass: нужен pp, он объявлен в своём блоке {...}; вынеси его описание наружу или создай заново:
			D3D12_GRAPHICS_PIPELINE_STATE_DESC skp = sk;      // sk: основной PSO со скиннингом
			skp.VS = CD3DX12_SHADER_BYTECODE(skinPrepassVS.Get());
			skp.PS = CD3DX12_SHADER_BYTECODE(ppPS.Get());     // тот же PSPrepass
			skp.SampleDesc.Count = 1;
			skp.RTVFormats[0] = HdrFormat;
			my_device->CreateGraphicsPipelineState(&skp, IID_PPV_ARGS(&m_psoSkinPrepass));
		}
			
		

		D3D12_RENDER_TARGET_BLEND_DESC glowBlend = {};
		glowBlend.BlendEnable = TRUE;
		glowBlend.LogicOpEnable = FALSE;
		glowBlend.SrcBlend = D3D12_BLEND_SRC_ALPHA;
		glowBlend.DestBlend = D3D12_BLEND_ONE;
		glowBlend.BlendOp = D3D12_BLEND_OP_ADD;
		glowBlend.SrcBlendAlpha = D3D12_BLEND_ONE;
		glowBlend.DestBlendAlpha = D3D12_BLEND_ZERO;
		glowBlend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
		glowBlend.LogicOp = D3D12_LOGIC_OP_NOOP;
		glowBlend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

		psoDescriptor.BlendState.RenderTarget[0] = glowBlend;
		psoDescriptor.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
		psoDescriptor.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
		my_device->CreateGraphicsPipelineState(&psoDescriptor, IID_PPV_ARGS(&m_pipelineStateGlow));
	}

	//Create Command Last
	my_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_commandAllocator.Get(), m_pipelineState.Get(), IID_PPV_ARGS(&m_commandList));

	//Vertex Buffer
	{
		std::vector<Vertex> verts;
		std::vector<UINT32> idx;

		// углы грани перечисляются ПО ЧАСОВОЙ при взгляде на неё снаружи
		auto addFace = [&](DirectX::XMFLOAT3 tl, DirectX::XMFLOAT3 tr,
			DirectX::XMFLOAT3 br, DirectX::XMFLOAT3 bl,
			DirectX::XMFLOAT4 c, DirectX::XMFLOAT3 n)
			{
				using namespace DirectX;
				XMVECTOR T = XMVector3Normalize(XMLoadFloat3(&tr) - XMLoadFloat3(&tl));   // U растёт tl -> tr
				XMVECTOR Bv = XMLoadFloat3(&bl) - XMLoadFloat3(&tl);                       // V растёт tl -> bl
				float w = XMVectorGetX(XMVector3Dot(XMVector3Cross(XMLoadFloat3(&n), T), Bv)) < 0 ? -1.0f : 1.0f;
				XMFLOAT4 t; XMStoreFloat3((XMFLOAT3*)&t, T); t.w = w;

				UINT32 b = (UINT32)verts.size();
				verts.push_back({ tl, c, {0.0f, 0.0f}, n, t });
				verts.push_back({ tr, c, {1.0f, 0.0f}, n, t });
				verts.push_back({ br, c, {1.0f, 1.0f}, n, t });
				verts.push_back({ bl, c, {0.0f, 1.0f}, n, t });
				UINT32 f[] = { 0, 1, 2,  0, 2, 3 };
				for (UINT32 i : f) idx.push_back(b + i);
			};

		const float h = 0.5f;
		addFace({ -h, h,-h }, { h, h,-h }, { h,-h,-h }, { -h,-h,-h }, { 1.0f, 0.2f, 0.2f, 1.0f }, { 0, 0,-1 });   // -Z
		addFace({ h, h, h }, { -h, h, h }, { -h,-h, h }, { h,-h, h }, { 0.2f, 1.0f, 0.2f, 1.0f }, { 0, 0, 1 });   // +Z
		addFace({ h, h,-h }, { h, h, h }, { h,-h, h }, { h,-h,-h }, { 0.2f, 0.4f, 1.0f, 1.0f }, { 1, 0, 0 });   // +X
		addFace({ -h, h, h }, { -h, h,-h }, { -h,-h,-h }, { -h,-h, h }, { 1.0f, 1.0f, 0.2f, 1.0f }, { -1, 0, 0 });   // -X
		addFace({ -h, h, h }, { h, h, h }, { h, h,-h }, { -h, h,-h }, { 0.2f, 1.0f, 1.0f, 1.0f }, { 0, 1, 0 });   // +Y
		addFace({ h,-h, h }, { -h,-h, h }, { -h,-h,-h }, { h,-h,-h }, { 1.0f, 0.2f, 1.0f, 1.0f }, { 0,-1, 0 });   // -Y

		m_cube = { (UINT)idx.size(), 0, 0 };
		//const UINT floorIndexBase = (UINT)idx.size();
		//const float fh = 8.0f;     // половина стороны, пол 16 x 16
		//const float fy = -1.0f;    // высота пола
		//addFace({ -fh, fy, fh }, { fh, fy, fh }, { fh, fy,-fh }, { -fh, fy,-fh },
		//	{ 0.6f, 0.65f, 0.7f, 1.0f }, { 0, 1, 0 });
		//m_floor = { 6, floorIndexBase, 0 };
		// ---- шар ----
		const UINT sphereVertexBase = (UINT)verts.size();
		const UINT sphereIndexBase = (UINT)idx.size();

		const int stacks = 16;
		const int slices = 32;
		const float radius = 0.6f;
		const float pi = 3.14159265f;

		for (int i = 0; i <= stacks; ++i)
		{
			float phi = pi * i / stacks;
			float y = radius * cosf(phi);
			float ring = radius * sinf(phi);

			for (int j = 0; j <= slices; ++j)
			{
				float theta = 2.0f * pi * j / slices;
				float v = (float)i / stacks;
				DirectX::XMFLOAT4 col = { 1.0f - 0.7f * v, 0.5f, 0.3f + 0.7f * v, 1.0f };
				float nx = sinf(phi) * cosf(theta);
				float ny = cosf(phi);
				float nz = sinf(phi) * sinf(theta);

				verts.push_back({ {radius * nx, radius * ny, radius * nz}, col,
				  {(float)j / slices, v}, {nx, ny, nz},
				  { -sinf(theta), 0.0f, cosf(theta), 1.0f } });
			}
		}
	    
		for (int i = 0; i < stacks; ++i)
			for (int j = 0; j < slices; ++j)
			{
				UINT32 a = (UINT32)(i * (slices + 1) + j);
				UINT32 b = a + slices + 1;
				UINT32 f[] = { a, a + 1, b + 1,  a, b + 1, b };
				for (UINT32 k : f) idx.push_back(k);
			}
		m_sphere = { (UINT)idx.size() - sphereIndexBase, sphereIndexBase, (INT)sphereVertexBase };

		m_model = LoadObj(GetAssettsFullPath(L"model.mdl"), verts, idx);

		GenerateHeightmap(12345);                        // сгенерить heightmap
		m_terrain = BuildTerrainMesh(verts, idx);        // добавить вершины в общий VB/IB

		// помощник: создать upload-буфер и залить в него данные
		auto createBuffer = [&](const void* data, UINT size, Microsoft::WRL::ComPtr<ID3D12Resource>& res)
			{
				CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_UPLOAD);
				CD3DX12_RESOURCE_DESC rd = CD3DX12_RESOURCE_DESC::Buffer(size);
				my_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
					D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&res));
				UINT8* p;
				CD3DX12_RANGE rr(0, 0);
				res->Map(0, &rr, reinterpret_cast<void**>(&p));
				memcpy(p, data, size);
				res->Unmap(0, nullptr);
			};

		const UINT vbSize = (UINT)(verts.size() * sizeof(Vertex));
		const UINT ibSize = (UINT)(idx.size() * sizeof(UINT32));
		createBuffer(verts.data(), vbSize, m_vertexBuffer);
		createBuffer(idx.data(), ibSize, m_indexBuffer);

		m_vertexBufferViews.BufferLocation = m_vertexBuffer->GetGPUVirtualAddress();
		m_vertexBufferViews.StrideInBytes = sizeof(Vertex);
		m_vertexBufferViews.SizeInBytes = vbSize;

		m_indexBufferView.BufferLocation = m_indexBuffer->GetGPUVirtualAddress();
		m_indexBufferView.Format = DXGI_FORMAT_R32_UINT;
		m_indexBufferView.SizeInBytes = ibSize;
	}
	{
		const UINT size = MaxFxQuads * 6 * sizeof(Vertex);
		CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_UPLOAD);
		CD3DX12_RESOURCE_DESC rd = CD3DX12_RESOURCE_DESC::Buffer(size);
		my_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
			D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_fxBuffer));

		CD3DX12_RANGE rr(0, 0);
		m_fxBuffer->Map(0, &rr, reinterpret_cast<void**>(&m_fxMapped));   // держим замапленным

		m_fxView.BufferLocation = m_fxBuffer->GetGPUVirtualAddress();
		m_fxView.StrideInBytes = sizeof(Vertex);
		m_fxView.SizeInBytes = size;
	}
	std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> uploadKeep;
	Microsoft::WRL::ComPtr<ID3D12Resource> textureUploadHeap;
	{
		//D3D12_DESCRIPTOR_HEAP_DESC srvHeapDesc = {};
		//srvHeapDesc.NumDescriptors = 2 * MaxTextures;
		//srvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		//srvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		//my_device->CreateDescriptorHeap(&srvHeapDesc, IID_PPV_ARGS(&m_srvHeap));
		//m_srvInc = my_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		//D3D12_RESOURCE_DESC textureDesc = {};
		//textureDesc.MipLevels = 1;
		//textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		//textureDesc.Width = TextureWidth;
		//textureDesc.Height = TextureHeight;
		//textureDesc.Flags = D3D12_RESOURCE_FLAG_NONE;
		//textureDesc.DepthOrArraySize = 1;
		//textureDesc.SampleDesc.Count = 1;
		//textureDesc.SampleDesc.Quality = 0;
		//textureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;

		//CD3DX12_HEAP_PROPERTIES defaultHeapProps(D3D12_HEAP_TYPE_DEFAULT);
		//my_device->CreateCommittedResource(&defaultHeapProps, D3D12_HEAP_FLAG_NONE, &textureDesc,
		//	D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_texture));

		//const UINT64 uploadSize = GetRequiredIntermediateSize(m_texture.Get(), 0, 1);
		//CD3DX12_HEAP_PROPERTIES uploadHeapProps(D3D12_HEAP_TYPE_UPLOAD);
		//CD3DX12_RESOURCE_DESC uploadDesc = CD3DX12_RESOURCE_DESC::Buffer(uploadSize);
		//my_device->CreateCommittedResource(&uploadHeapProps, D3D12_HEAP_FLAG_NONE, &uploadDesc,
		//	D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&textureUploadHeap));

		//std::vector<UINT8> texels = GetTextureData();

		//D3D12_SUBRESOURCE_DATA textureData = {};
		//textureData.pData = texels.data();
		//textureData.RowPitch = TextureWidth * TexturePixelSize;
		//textureData.SlicePitch = textureData.RowPitch * TextureHeight;

		//UpdateSubresources(m_commandList.Get(), m_texture.Get(), textureUploadHeap.Get(), 0, 0, 1, &textureData);

		//CD3DX12_RESOURCE_BARRIER texBarrier = CD3DX12_RESOURCE_BARRIER::Transition(m_texture.Get(),
		//	D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		//m_commandList->ResourceBarrier(1, &texBarrier);

		//D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
		//srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		//srvDesc.Format = textureDesc.Format;
		//srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		//srvDesc.Texture2D.MipLevels = 1;
		//my_device->CreateShaderResourceView(m_texture.Get(), &srvDesc, m_srvHeap->GetCPUDescriptorHandleForHeapStart());
		D3D12_DESCRIPTOR_HEAP_DESC srvHeapDesc = {};
		srvHeapDesc.NumDescriptors = 4 * MaxTextures + 4;
		srvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		srvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		my_device->CreateDescriptorHeap(&srvHeapDesc, IID_PPV_ARGS(&m_srvHeap));
		m_srvInc = my_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

		std::vector<UINT8> texels = GetTextureData();
		CreateTextureWithMips(texels.data(), TextureWidth, TextureHeight, m_texture, textureUploadHeap);

		D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
		srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		srvDesc.Texture2D.MipLevels = (UINT)-1;
		my_device->CreateShaderResourceView(m_texture.Get(), &srvDesc, m_srvHeap->GetCPUDescriptorHandleForHeapStart());
	}
	{
		CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_DEFAULT);

		D3D12_RESOURCE_DESC hdrDesc =
			CD3DX12_RESOURCE_DESC::Tex2D(
				DXGI_FORMAT_R16G16B16A16_FLOAT,
				m_weight,
				m_height,
				1,
				1,
				1,
				0,
				D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET
			);

		D3D12_CLEAR_VALUE hdrClear = {};
		hdrClear.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
		hdrClear.Color[0] = 0.0f;
		hdrClear.Color[1] = 0.0f;
		hdrClear.Color[2] = 0.0f;
		hdrClear.Color[3] = 1.0f;

	   my_device->CreateCommittedResource(
			&hp,
			D3D12_HEAP_FLAG_NONE,
			&hdrDesc,
			D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
			&hdrClear,
			IID_PPV_ARGS(&m_hdrResolved)
		);
	}
	{
		D3D12_DESCRIPTOR_HEAP_DESC hdrHeapDesc = {};
		hdrHeapDesc.NumDescriptors = 1;
		hdrHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		hdrHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

		my_device->CreateDescriptorHeap(
			&hdrHeapDesc,
			IID_PPV_ARGS(&m_hdrSrvHeap)
		);

		// SRV для m_hdrResolved
		D3D12_SHADER_RESOURCE_VIEW_DESC hdrSrvDesc = {};
		hdrSrvDesc.Shader4ComponentMapping =
			D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;

		hdrSrvDesc.Format = HdrFormat;
		hdrSrvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		hdrSrvDesc.Texture2D.MipLevels = 1;

		my_device->CreateShaderResourceView(
			m_hdrResolved.Get(),
			&hdrSrvDesc,
			m_hdrSrvHeap->GetCPUDescriptorHandleForHeapStart()
		);
	}
	{
		// --- CSM: текстура-массив на NumCascades ---
		CD3DX12_RESOURCE_DESC sd = CD3DX12_RESOURCE_DESC::Tex2D(
			DXGI_FORMAT_R32_TYPELESS, CascadeSize, CascadeSize,
			NumCascades, 1, 1, 0,
			D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);

		D3D12_CLEAR_VALUE cv = {};
		cv.Format = DXGI_FORMAT_D32_FLOAT;
		cv.DepthStencil.Depth = 1.0f;

		CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_DEFAULT);
		my_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &sd,
			D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &cv, IID_PPV_ARGS(&m_shadowMap));

		// --- DSV heap: NumCascades дескрипторов ---
		D3D12_DESCRIPTOR_HEAP_DESC dh = {};
		dh.NumDescriptors = NumCascades;
		dh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
		my_device->CreateDescriptorHeap(&dh, IID_PPV_ARGS(&m_cascadeDsvHeap));

		const UINT dsvInc = my_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
		for (UINT c = 0; c < NumCascades; ++c)
		{
			D3D12_DEPTH_STENCIL_VIEW_DESC dsv = {};
			dsv.Format = DXGI_FORMAT_D32_FLOAT;
			dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
			dsv.Texture2DArray.MipSlice = 0;
			dsv.Texture2DArray.FirstArraySlice = c;
			dsv.Texture2DArray.ArraySize = 1;

			CD3DX12_CPU_DESCRIPTOR_HANDLE h(
				m_cascadeDsvHeap->GetCPUDescriptorHandleForHeapStart(), c, dsvInc);
			my_device->CreateDepthStencilView(m_shadowMap.Get(), &dsv, h);
		}

		// --- SRV на весь массив ---
		D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
		sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		sv.Format = DXGI_FORMAT_R32_FLOAT;
		sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
		sv.Texture2DArray.MipLevels = 1;
		sv.Texture2DArray.FirstArraySlice = 0;
		sv.Texture2DArray.ArraySize = NumCascades;

		CD3DX12_CPU_DESCRIPTOR_HANDLE srvSlot1(
			m_srvHeap->GetCPUDescriptorHandleForHeapStart(), 1, m_srvInc);
		my_device->CreateShaderResourceView(m_shadowMap.Get(), &sv, srvSlot1);

		m_shadowViewport = { 0.0f, 0.0f, (float)CascadeSize, (float)CascadeSize, 0.0f, 1.0f };
		m_shadowScissor = { 0, 0, (LONG)CascadeSize, (LONG)CascadeSize };
	}
	{
       const UINT size = (sizeof(LightData) + 255) & ~255u;
	   CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_UPLOAD);
	   CD3DX12_RESOURCE_DESC rd = CD3DX12_RESOURCE_DESC::Buffer(size);
	   my_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
	   D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_lightBuffer));
	   CD3DX12_RANGE rr(0, 0);
	   m_lightBuffer->Map(0, &rr, reinterpret_cast<void**>(&m_lightMapped));
    }
	CreateSsaoResources();
	CreateIbl();
	{
		auto nd = GetNormalData();
		SetNormalSlot(0, nd.data(), TextureWidth, TextureHeight, uploadKeep);
	}
	{
		auto md = GetMRData();
		SetMRSlot(0, md.data(), TextureWidth, TextureHeight, uploadKeep);
	}
	m_textureCount = 1;
	UINT modelTex = LoadTextureFileAsync(L"D:\\Мои проект\\3d Game Engine last\\model.png"/*, uploadKeep*/);

	// ============================================================
		// === INSTANCING: Fox instance buffer (per-instance data) =====
		// ============================================================
	{
		const UINT size = MaxFoxInstances * sizeof(FoxInstanceGPU);
		CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_UPLOAD);
		CD3DX12_RESOURCE_DESC rd = CD3DX12_RESOURCE_DESC::Buffer(size);
		if (FAILED(my_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
			D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_foxInstanceBuf))))
			throw std::runtime_error("m_foxInstanceBuf creation failed");
		CD3DX12_RANGE rr(0, 0);
		m_foxInstanceBuf->Map(0, &rr, reinterpret_cast<void**>(&m_foxInstanceMapped));
	}

	// ============================================================
	// === INSTANCING: All fox bones (MaxFoxInstances × MaxBones) =
	// ============================================================
	{
		const UINT size = MaxFoxInstances * MaxBones * sizeof(DirectX::XMFLOAT4X4);
		CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_UPLOAD);
		CD3DX12_RESOURCE_DESC rd = CD3DX12_RESOURCE_DESC::Buffer(size);
		if (FAILED(my_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
			D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_allFoxBonesBuf))))
			throw std::runtime_error("m_allFoxBonesBuf creation failed");
		CD3DX12_RANGE rr(0, 0);
		m_allFoxBonesBuf->Map(0, &rr, reinterpret_cast<void**>(&m_allFoxBonesMapped));
	}

	m_objects.clear();
	{   // пол
		auto& terr = AddObject(10, { 0, 0, 0 }, 1.0f);
		terr.mat.metallic = 0.0f;
		terr.mat.roughness = 0.8f;
		/*terr.mat.textureId = modelTex;*/
	}
	{   // куб с оранжевым ореолом
		auto& o = AddObject(0, { -1.2f, 0.0f, 0.0f }, 1.0f);
		o.rotSpeed = { 0.625f, 1.25f, 0.0f };
		o.mat.glow = true; o.mat.glowColor = { 1.0f, 0.63f, 0.16f }; o.mat.glowSize = 1.0f;
	}
	{   // шар с синим ореолом
		auto& o = AddObject(1, { 1.2f, 0.0f, 0.0f }, 1.0f);
		o.rotSpeed = { 0.0f, -1.25f, 0.0f };
		o.mat.pulse = 0.1f;
		o.mat.glow = true; o.mat.glowColor = { 0.3f, 0.6f, 1.0f }; o.mat.glowSize = 1.1f;
	}

	AddObject(0, { -3.0f, -0.7f,  2.0f }, 0.6f).rotSpeed = { 0.0f,  0.625f, 0.0f };
	AddObject(0, { 3.5f, -0.5f, -2.0f }, 1.0f).rotSpeed = { 0.0f, -0.375f, 0.0f };

	auto ball = [&](DirectX::XMFLOAT3 p, float s, float rest, DirectX::XMFLOAT3 v)
		{
			auto& o = AddObject(1, p, s);
			o.dynamic = true; o.restitution = rest; o.vel = v;
		};
	ball({ -3.0f, -0.4f,  3.0f }, 1.0f, 0.7f, { 3.0f, 0.0f, 0.0f });
	ball({ 3.0f, -0.4f,  3.0f }, 0.6f, 0.7f, { -3.0f, 0.0f, 0.0f });
	ball({ 0.0f,  3.0f, -3.0f }, 0.8f, 0.5f, { 0.0f, 0.0f, 0.0f });
	ball({ 0.1f, -0.4f, -3.0f }, 1.0f, 0.3f, { 0.0f, 0.0f, 0.0f });
	ball({ 0.1f, -0.4f, -3.0f }, 1.0f, 0.3f, { 0.0f, 0.0f, 0.0f });

	// модель из OBJ (меш номер 3)
	auto& obj = AddObject(3, { -5.0f, -0.25f, -5.0f }, 2.0f);
	obj.mat.textureId = modelTex;

	for (int i = 0; i < 5; ++i)
	{
		const float r = i / 4.0f;
		auto& a = AddObject(1, { -2.0f + i * 1.0f, -0.4f, 5.0f }, 0.7f);
		a.mat.metallic = 0.0f;  a.mat.roughness = 0.1f + 0.9f * r;   // пластик
		auto& b = AddObject(1, { -2.0f + i * 1.0f,  0.6f, 5.0f }, 0.7f);
		b.mat.metallic = 1.0f;  b.mat.roughness = 0.1f + 0.9f * r;   // металл
	}

	SkinnedModel sm;

	// Получаем полный Unicode-путь
	std::wstring wp = L"D:\\models\\Fox.glb";

	// Преобразуем UTF-16 в UTF-8
	int len = WideCharToMultiByte(
		CP_UTF8, 0,
		wp.c_str(), -1,
		nullptr, 0,
		nullptr, nullptr
	);

	if (len <= 0)
		return;

	std::string p(len, '\0');

	WideCharToMultiByte(
		CP_UTF8, 0,
		wp.c_str(), -1,
		p.data(), len,
		nullptr, nullptr
	);

	p.pop_back();

	// Загружаем модель
	if (!LoadGltf(p, sm))
	{
		std::cout << "GLTF: загрузка не удалась (нужен skin, joints, weights)\n";
	}
	else
	{
		std::cout << "GLTF: вершин " << sm.verts.size()
			<< ", индексов " << sm.idx.size()
			<< ", костей " << sm.bones.size()
			<< ", клипов " << sm.clips.size()
			<< ", длина клипа "
			<< (sm.clips.empty() ? 0.0f : sm.clips[0].duration)
			<< " с\n";

		for (size_t i = 0; i < sm.bones.size() && i < 8; ++i)
		{
			std::cout << "  кость " << i
				<< ": " << sm.bones[i].name
				<< ", родитель " << sm.bones[i].parent
				<< "\n";
		}

		TestBindPose(sm);
	}

	if (LoadGltf(p, m_skinModel))
	{
		m_hasSkin = true;

		// === 1. Загрузка VB / IB для скиннинга (общие для всех лис) ===
		auto upload = [&](const void* data, UINT size, Microsoft::WRL::ComPtr<ID3D12Resource>& r)
			{
				CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_UPLOAD);
				CD3DX12_RESOURCE_DESC rd = CD3DX12_RESOURCE_DESC::Buffer(size);
				my_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
					D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&r));
				void* dst; CD3DX12_RANGE rr(0, 0);
				r->Map(0, &rr, &dst); memcpy(dst, data, size); r->Unmap(0, nullptr);
			};

		UINT vb = (UINT)(m_skinModel.verts.size() * sizeof(SkinVertex));
		UINT ib = (UINT)(m_skinModel.idx.size() * sizeof(UINT32));
		upload(m_skinModel.verts.data(), vb, m_skinVB);
		upload(m_skinModel.idx.data(), ib, m_skinIB);
		m_skinVBV = { m_skinVB->GetGPUVirtualAddress(), vb, sizeof(SkinVertex) };
		m_skinIBV = { m_skinIB->GetGPUVirtualAddress(), ib, DXGI_FORMAT_R32_UINT };
		m_skinIndexCount = (UINT)m_skinModel.idx.size();

		// (m_boneBuf больше НЕ создаём — он per-fox, в AddFox)

		// === 2. Загрузка текстуры лисы (до AddFox!) ===
		if (!m_skinModel.texData.empty())
		{
			int w = 0, h = 0, c = 0;
			unsigned char* px = stbi_load_from_memory(
				m_skinModel.texData.data(),
				(int)m_skinModel.texData.size(),
				&w, &h, &c, 4);

			m_skinModel.texData.clear();
			m_skinModel.texData.shrink_to_fit();

			if (!px)
			{
				OutputDebugStringA("GLTF: texture decode failed, using fallback\n");
			}
			else
			{
				try
				{
					const UINT k = m_textureCount;
					if (k >= MaxTextures) throw std::runtime_error("too many textures");

					Microsoft::WRL::ComPtr<ID3D12Resource> tex, uploadTex;
					CreateTextureWithMips(px, w, h, tex, uploadTex);
					stbi_image_free(px);
					px = nullptr;

					// BaseColor SRV -> 4k
					D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
					srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
					srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
					srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
					srv.Texture2D.MipLevels = (UINT)-1;
					CD3DX12_CPU_DESCRIPTOR_HANDLE texSlot(
						m_srvHeap->GetCPUDescriptorHandleForHeapStart(),
						4 * k, m_srvInc);
					my_device->CreateShaderResourceView(tex.Get(), &srv, texSlot);

					// Shadow SRV -> 4k+1
					D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
					sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
					sv.Format = DXGI_FORMAT_R32_FLOAT;
					sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
					sv.Texture2D.MipLevels = 1;
					CD3DX12_CPU_DESCRIPTOR_HANDLE shadowSlot(
						m_srvHeap->GetCPUDescriptorHandleForHeapStart(),
						4 * k + 1, m_srvInc);
					my_device->CreateShaderResourceView(m_shadowMap.Get(), &sv, shadowSlot);

					m_textures.push_back(tex);
					uploadKeep.push_back(uploadTex);

					// Normal -> 4k+2
					std::vector<UINT8> flat(4 * 4 * 4);
					for (size_t i = 0; i < flat.size(); i += 4) {
						flat[i] = 128; flat[i + 1] = 128; flat[i + 2] = 255; flat[i + 3] = 255;
					}
					SetNormalSlot(k, flat.data(), 4, 4, uploadKeep);

					// MR -> 4k+3
					std::vector<UINT8> white(4 * 4 * 4, 255);
					SetMRSlot(k, white.data(), 4, 4, uploadKeep);

					m_foxTextureId = k;
					++m_textureCount;

					std::cout << "Fox texture loaded, id=" << k << "\n";
				}
				catch (const std::exception& e)
				{
					OutputDebugStringA("GLTF texture setup failed: ");
					OutputDebugStringA(e.what());
					OutputDebugStringA("\n");
					if (px) stbi_image_free(px);
				}
			}
		}

		// === 3. Спавн первой лисы — ПОСЛЕ текстуры ===
		AddFox({ 0.0f, -1.0f, 0.0f }, 0.01f);
	}
	
	D3D12_QUERY_HEAP_DESC qd = {};
	qd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
	qd.Count = MaxStamps;
	if (FAILED(my_device->CreateQueryHeap(&qd, IID_PPV_ARGS(&m_qHeap))))
		throw std::runtime_error("QueryHeap creation failed");

	CD3DX12_HEAP_PROPERTIES hpQ(D3D12_HEAP_TYPE_READBACK);
	CD3DX12_RESOURCE_DESC rdQ = CD3DX12_RESOURCE_DESC::Buffer(MaxStamps * sizeof(UINT64));
	if (FAILED(my_device->CreateCommittedResource(&hpQ, D3D12_HEAP_FLAG_NONE, &rdQ,
		D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&m_qRead))))
		throw std::runtime_error("Readback buffer creation failed");

	m_commandQueue->GetTimestampFrequency(&m_tsFreq);
	//Synchronization objects,upload to GPU
	{
		my_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence));
		m_fenceValue = 1;

		m_fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
		if (m_fenceEvent == nullptr)
		{
			throw std::runtime_error("CreateEvent failed");
		}
		HRESULT hr = m_commandList->Close();

		if (FAILED(hr))
			throw std::runtime_error("CommandList Close failed");

		// Отправляем команды на GPU
		ID3D12CommandList* ppCommandLists[] =
		{
			m_commandList.Get()
		};

		m_commandQueue->ExecuteCommandLists(
			_countof(ppCommandLists),
			ppCommandLists
		);

		WaitforPreviousFrame();
	}
}

void Game3::PopulateCommandList()
{
	static bool printed = false;
	if (!printed) {
		printed = true;

		AllocConsole();
		FILE* f;
		freopen_s(&f, "CONOUT$", "w", stdout);   // направить cout в новую консоль

		for (size_t i = 0; i < m_objects.size(); ++i) {
			const auto& o = m_objects[i];
			std::cout << "[" << i << "] mesh=" << o.meshId
				<< " tex=" << o.mat.textureId
				<< " vis=" << o.visible
				<< " pos=(" << o.pos.x << " " << o.pos.y << " " << o.pos.z << ")"
				<< " scale=" << o.scale << "\n";
		}
		std::cout << std::flush;
	}
	m_stampCount = 0;
	auto stamp = [&](const char* name) {
		if (m_stampCount < MaxStamps) {
			m_passName[m_stampCount] = name;
			m_commandList->EndQuery(m_qHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, m_stampCount++);
		}
		};

	
	m_constants.time = m_time;
	m_constants.mode = 0.0f;

	m_commandAllocator->Reset();
	m_commandList->Reset(m_commandAllocator.Get(), m_pipelineState.Get());
	//1 вариант догрузки текстур
	// === Async texture upload (в текущий cmd list) ===
	for (auto it = m_pendingTextures.begin(); it != m_pendingTextures.end(); )
	{
		if (it->future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		{
			++it; continue;
		}

		RawImage img = it->future.get();
		if (img.pixels.empty()) { it = m_pendingTextures.erase(it); continue; }

		// CreateTextureWithMips использует m_commandList — теперь открыт ✅
		Microsoft::WRL::ComPtr<ID3D12Resource> tex, upload;
		CreateTextureWithMips(img.pixels.data(), img.width, img.height, tex, upload);

		// Обновить SRV
		D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
		srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
		srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		srv.Texture2D.MipLevels = (UINT)-1;
		CD3DX12_CPU_DESCRIPTOR_HANDLE slot(
			m_srvHeap->GetCPUDescriptorHandleForHeapStart(),
			4 * it->textureId, m_srvInc);
		my_device->CreateShaderResourceView(tex.Get(), &srv, slot);

		m_textures.push_back(tex);
		m_asyncUploadKeep.push_back(upload);

		it = m_pendingTextures.erase(it);
	}
	m_commandList->Reset(m_commandAllocator.Get(), m_pipelineState.Get());
	stamp("start");
	m_commandList->SetGraphicsRootSignature(m_rootSignature.Get());
	m_commandList->SetGraphicsRootConstantBufferView(2, m_lightBuffer->GetGPUVirtualAddress());
	m_commandList->RSSetViewports(1, &m_viewport);
	m_commandList->RSSetScissorRects(1, &m_scissorRect);

	
	CD3DX12_RESOURCE_BARRIER toDepth = CD3DX12_RESOURCE_BARRIER::Transition(
		m_shadowMap.Get(),
		D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
		D3D12_RESOURCE_STATE_DEPTH_WRITE);
	m_commandList->ResourceBarrier(1, &toDepth);

	const UINT dsvInc = my_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);

	for (UINT c = 0; c < NumCascades; ++c)
	{
		CD3DX12_CPU_DESCRIPTOR_HANDLE dsv(
			m_cascadeDsvHeap->GetCPUDescriptorHandleForHeapStart(), c, dsvInc);
		m_commandList->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
		m_commandList->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
		m_commandList->RSSetViewports(1, &m_shadowViewport);
		m_commandList->RSSetScissorRects(1, &m_shadowScissor);

		m_commandList->SetPipelineState(m_pipelineStateShadow.Get());
		m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		m_commandList->IASetVertexBuffers(0, 1, &m_vertexBufferViews);
		m_commandList->IASetIndexBuffer(&m_indexBufferView);

		// === CASCADE FRUSTUM CULLING ===
		DirectX::XMMATRIX lvp = DirectX::XMMatrixTranspose(DirectX::XMLoadFloat4x4(&m_lightMapped->lightVP[c]));

		DirectX::XMFLOAT4 lplanes[6];
		{
			DirectX::XMFLOAT4X4 m; DirectX::XMStoreFloat4x4(&m, lvp);
			lplanes[0] = { m._14 + m._11, m._24 + m._21, m._34 + m._31, m._44 + m._41 };
			lplanes[1] = { m._14 - m._11, m._24 - m._21, m._34 - m._31, m._44 - m._41 };
			lplanes[2] = { m._14 + m._12, m._24 + m._22, m._34 + m._32, m._44 + m._42 };
			lplanes[3] = { m._14 - m._12, m._24 - m._22, m._34 - m._32, m._44 - m._42 };
			lplanes[4] = { m._14 + m._13, m._24 + m._23, m._34 + m._33, m._44 + m._43 };
			lplanes[5] = { m._14 - m._13, m._24 - m._23, m._34 - m._33, m._44 - m._43 };
			for (int p = 0; p < 6; ++p) {
				float len = sqrtf(lplanes[p].x * lplanes[p].x + lplanes[p].y * lplanes[p].y + lplanes[p].z * lplanes[p].z);
				lplanes[p].x /= len; lplanes[p].y /= len; lplanes[p].z /= len; lplanes[p].w /= len;
			}
		}

		// Статические объекты
		for (const SceneObject& o : m_objects)
		{
			if (o.meshId == 2) continue;
			if (o.meshId == 100) continue;
			if (!o.visible) continue;

			float r = o.scale * 1.732f;
			if (o.meshId == 1) r = o.scale;
			if (o.meshId == 3) r = o.scale * 2.0f;

			bool inCascade = true;
			for (int p = 0; p < 6; ++p) {
				float d = lplanes[p].x * o.pos.x + lplanes[p].y * o.pos.y + lplanes[p].z * o.pos.z + lplanes[p].w;
				if (d < -r) { inCascade = false; break; }
			}
			if (!inCascade) continue;

			m_constants.mvp = o.lightMvpC[c];
			m_constants.pulse = o.mat.pulse;
			m_commandList->SetGraphicsRoot32BitConstants(0, 48, &m_constants, 0);
			const auto& m = MeshOf(o.meshId);
			m_commandList->DrawIndexedInstanced(m.indexCount, 1, m.firstIndex, m.baseVertex, 0);
		}

		// === Лиса (Instanced Shadow Pass) ===
		if (m_hasSkin && m_visibleFoxCount > 0)
		{
			m_commandList->SetPipelineState(m_psoSkinShadow.Get());

			// Привязываем структурированные буферы (t8 и t9)
			m_commandList->SetGraphicsRootShaderResourceView(6, m_foxInstanceBuf->GetGPUVirtualAddress());
			m_commandList->SetGraphicsRootShaderResourceView(7, m_allFoxBonesBuf->GetGPUVirtualAddress());

			m_commandList->IASetVertexBuffers(0, 1, &m_skinVBV);
			m_commandList->IASetIndexBuffer(&m_skinIBV);

			// ★ ПЕРЕДАЕМ ИНДЕКС КАСКАДА (c) ЧЕРЕЗ material.z
			m_constants.material = { 0.0f, 0.0f, (float)c, 0.0f };
			m_commandList->SetGraphicsRoot32BitConstants(0, 48, &m_constants, 0);

			// ОДИН вызов отрисовки для ВСЕХ видимых лис
			m_commandList->DrawIndexedInstanced(m_skinIndexCount, m_visibleFoxCount, 0, 0, 0);
		}
	}

	CD3DX12_RESOURCE_BARRIER toSrv = CD3DX12_RESOURCE_BARRIER::Transition(
		m_shadowMap.Get(),
		D3D12_RESOURCE_STATE_DEPTH_WRITE,
		D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	m_commandList->ResourceBarrier(1, &toSrv);
	m_commandList->RSSetViewports(1, &m_viewport);
	m_commandList->RSSetScissorRects(1, &m_scissorRect);
	stamp("shadow");

	
	// ===== prepass: нормаль + глубина (без MSAA) =====
	{
		CD3DX12_RESOURCE_BARRIER b = CD3DX12_RESOURCE_BARRIER::Transition(m_gbuffer.Get(),
			D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
		m_commandList->ResourceBarrier(1, &b);

		D3D12_CPU_DESCRIPTOR_HANDLE grtv = m_ssaoRtvHeap->GetCPUDescriptorHandleForHeapStart();
		D3D12_CPU_DESCRIPTOR_HANDLE gdsv = m_ssaoDsvHeap->GetCPUDescriptorHandleForHeapStart();
		m_commandList->OMSetRenderTargets(1, &grtv, FALSE, &gdsv);
		const float gclr[4] = { 0, 0, 1, 1000 };
		m_commandList->ClearRenderTargetView(grtv, gclr, 0, nullptr);
		m_commandList->ClearDepthStencilView(gdsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

		m_commandList->SetPipelineState(m_pipelineStatePrepass.Get());
		m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		m_commandList->IASetVertexBuffers(0, 1, &m_vertexBufferViews);
		m_commandList->IASetIndexBuffer(&m_indexBufferView);

		m_constants.mode = 0.0f;
		for (const SceneObject& o : m_objects)
		{
			if (o.meshId == 100) continue;
			if (!o.visible) continue;
			m_constants.mvp = o.mvp;
			m_constants.world = o.world;
			m_constants.pulse = o.mat.pulse;
			m_commandList->SetGraphicsRoot32BitConstants(0, 48, &m_constants, 0);
			const auto& m = MeshOf(o.meshId);
			m_commandList->DrawIndexedInstanced(m.indexCount, 1, m.firstIndex, m.baseVertex, 0);
		}
		if (m_hasSkin && m_visibleFoxCount > 0)
		{
			m_commandList->SetPipelineState(m_psoSkinPrepass.Get());
			m_commandList->SetGraphicsRootShaderResourceView(6, m_foxInstanceBuf->GetGPUVirtualAddress());
			m_commandList->SetGraphicsRootShaderResourceView(7, m_allFoxBonesBuf->GetGPUVirtualAddress());
			m_commandList->IASetVertexBuffers(0, 1, &m_skinVBV);
			m_commandList->IASetIndexBuffer(&m_skinIBV);
			m_commandList->DrawIndexedInstanced(m_skinIndexCount, m_visibleFoxCount, 0, 0, 0);
		}
		b = CD3DX12_RESOURCE_BARRIER::Transition(m_gbuffer.Get(),
			D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		m_commandList->ResourceBarrier(1, &b);
	}
	stamp("prepass");

	// ===== SSAO + размытие (половинное разрешение) =====
	{
		m_commandList->SetGraphicsRootSignature(m_ssaoRoot.Get());
		ID3D12DescriptorHeap* sh[] = { m_ssaoSrvHeap.Get() };
		m_commandList->SetDescriptorHeaps(1, sh);
		m_commandList->SetGraphicsRootConstantBufferView(0, m_ssaoCB->GetGPUVirtualAddress());
		m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

		// ★ viewport половинного разрешения
		D3D12_VIEWPORT ssaoVp = { 0, 0, (float)(m_weight / 2), (float)(m_height / 2), 0.0f, 1.0f };
		D3D12_RECT     ssaoSc = { 0, 0, (LONG)(m_weight / 2), (LONG)(m_height / 2) };
		m_commandList->RSSetViewports(1, &ssaoVp);
		m_commandList->RSSetScissorRects(1, &ssaoSc);

		auto fullPass = [&](ID3D12Resource* dst, UINT rtvSlot, UINT srvSlot, ID3D12PipelineState* pso)
		{
			CD3DX12_RESOURCE_BARRIER b1 = CD3DX12_RESOURCE_BARRIER::Transition(dst,
				D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
			m_commandList->ResourceBarrier(1, &b1);

			CD3DX12_CPU_DESCRIPTOR_HANDLE rtv(m_ssaoRtvHeap->GetCPUDescriptorHandleForHeapStart(),
				rtvSlot, m_rtvDescriptorHeapSize);
			m_commandList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
			m_commandList->SetPipelineState(pso);
			CD3DX12_GPU_DESCRIPTOR_HANDLE src(m_ssaoSrvHeap->GetGPUDescriptorHandleForHeapStart(), srvSlot, m_srvInc);
			m_commandList->SetGraphicsRootDescriptorTable(1, src);
			m_commandList->DrawInstanced(3, 1, 0, 0);

			CD3DX12_RESOURCE_BARRIER b2 = CD3DX12_RESOURCE_BARRIER::Transition(dst,
				D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
			m_commandList->ResourceBarrier(1, &b2);
		};
		fullPass(m_ssaoRaw.Get(), 1, 0, m_psoSsao.Get());
		fullPass(m_ssaoBlur.Get(), 2, 1, m_psoSsaoBlur.Get());

		// вернуть основной viewport
		m_commandList->RSSetViewports(1, &m_viewport);
		m_commandList->RSSetScissorRects(1, &m_scissorRect);

		m_commandList->SetGraphicsRootSignature(m_rootSignature.Get());
		m_commandList->SetGraphicsRootConstantBufferView(2, m_lightBuffer->GetGPUVirtualAddress());
	}
	stamp("ssao");
	D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = m_msaaRtvHeap->GetCPUDescriptorHandleForHeapStart();
	CD3DX12_CPU_DESCRIPTOR_HANDLE dsvHandle(m_dsvHeap->GetCPUDescriptorHandleForHeapStart());
	m_commandList->OMSetRenderTargets(1, &rtvHandle, FALSE, &dsvHandle);

	const float bgClearColor[] = { 0.01f, 0.01f, 0.01f, 1.0f };   // должен совпадать с cv.Color
	m_commandList->ClearRenderTargetView(rtvHandle, bgClearColor, 0, nullptr);
	m_commandList->ClearDepthStencilView(dsvHandle, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

	// небо: рисуем первым, без глубины
	m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_commandList->SetPipelineState(m_pipelineStateSky.Get());
	m_constants.mvp = m_invViewProj;
	m_constants.pulse = 0.0f;
	m_constants.mode = 0.0f;
	m_commandList->SetGraphicsRoot32BitConstants(0, 48, &m_constants, 0);
	m_commandList->DrawInstanced(3, 1, 0, 0);

	m_commandList->SetPipelineState(m_pipelineState.Get());   // вернуть обычный PSO

	m_commandList->IASetVertexBuffers(0, 1, &m_vertexBufferViews);
	m_commandList->IASetIndexBuffer(&m_indexBufferView);

	ID3D12DescriptorHeap* ppHeaps[] = { m_srvHeap.Get() };
	m_commandList->SetDescriptorHeaps(_countof(ppHeaps), ppHeaps);
	m_commandList->SetGraphicsRootDescriptorTable(1, m_srvHeap->GetGPUDescriptorHandleForHeapStart());

	CD3DX12_GPU_DESCRIPTOR_HANDLE ssaoH(m_srvHeap->GetGPUDescriptorHandleForHeapStart(), 4 * MaxTextures, m_srvInc);
	m_commandList->SetGraphicsRootDescriptorTable(3, ssaoH);

	CD3DX12_GPU_DESCRIPTOR_HANDLE iblH(m_srvHeap->GetGPUDescriptorHandleForHeapStart(), 4 * MaxTextures + 1, m_srvInc);
	m_commandList->SetGraphicsRootDescriptorTable(4, iblH);
	// все объекты сцены: пол, кубы, шары
	for (const SceneObject& o : m_objects)
	{
		// текстура объекта: пара (текстура, карта теней) с номером textureId
		if (o.meshId == 100) continue;
		if (!o.visible) continue;
		
		CD3DX12_GPU_DESCRIPTOR_HANDLE pair(m_srvHeap->GetGPUDescriptorHandleForHeapStart(),
			4 * o.mat.textureId, m_srvInc);
		m_commandList->SetGraphicsRootDescriptorTable(1, pair);

		m_constants.mvp = o.mvp;
		m_constants.world = o.world;
		m_constants.pulse = o.mat.pulse;
		m_constants.material = { o.mat.metallic, o.mat.roughness, 0.0f, 0.0f };
		m_commandList->SetGraphicsRoot32BitConstants(0, 48, &m_constants, 0);

		const auto& m = MeshOf(o.meshId);
		m_commandList->DrawIndexedInstanced(m.indexCount, 1, m.firstIndex, m.baseVertex, 0);
	}
	if (m_hasSkin && m_visibleFoxCount > 0)
	{
		m_commandList->SetPipelineState(m_psoSkin.Get());
		m_commandList->SetGraphicsRootDescriptorTable(1,
			CD3DX12_GPU_DESCRIPTOR_HANDLE(m_srvHeap->GetGPUDescriptorHandleForHeapStart(),
				4 * m_foxTextureId, m_srvInc));
		m_commandList->SetGraphicsRootShaderResourceView(6, m_foxInstanceBuf->GetGPUVirtualAddress());
		m_commandList->SetGraphicsRootShaderResourceView(7, m_allFoxBonesBuf->GetGPUVirtualAddress());
		m_commandList->IASetVertexBuffers(0, 1, &m_skinVBV);
		m_commandList->IASetIndexBuffer(&m_skinIBV);

		// ★ ДОБАВЬ ЭТУ СТРОКУ, чтобы у лис был правильный материал (а не от предыдущего куба)
		m_constants.material = { 0.0f, 0.5f, 0.0f, 0.0f };
		m_commandList->SetGraphicsRoot32BitConstants(0, 48, &m_constants, 0);

		m_commandList->DrawIndexedInstanced(m_skinIndexCount, m_visibleFoxCount, 0, 0, 0);
	}
	stamp("main");

	// ореолы и частицы
	if (m_fxVertexCount > 0)
	{
		m_commandList->SetPipelineState(m_pipelineStateGlow.Get());

		m_constants.mvp = m_viewProj;
		m_constants.pulse = 0.0f;
		m_constants.mode = 1.0f;
		m_commandList->SetGraphicsRoot32BitConstants(0, 48, &m_constants, 0);

		m_fxView.SizeInBytes = m_fxVertexCount * sizeof(Vertex);
		m_commandList->IASetVertexBuffers(0, 1, &m_fxView);
		m_commandList->DrawInstanced(m_fxVertexCount, 1, 0, 0);
	}

	if (m_dbgCount > 0)
	{
		m_commandList->SetPipelineState(m_psoDbg.Get());
		m_constants.mvp = m_viewProj;
		m_commandList->SetGraphicsRoot32BitConstants(0, 48, &m_constants, 0);
		m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_LINELIST);
		m_commandList->IASetVertexBuffers(0, 1, &m_dbgView);
		m_commandList->DrawInstanced(m_dbgCount, 1, 0, 0);
		m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	}
	stamp("fx");

	CD3DX12_RESOURCE_BARRIER toResolve[2] = {
			CD3DX12_RESOURCE_BARRIER::Transition(m_msaaRT.Get(),
				D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE),
			CD3DX12_RESOURCE_BARRIER::Transition(m_hdrResolved.Get(),
				D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RESOLVE_DEST) };
	m_commandList->ResourceBarrier(2, toResolve);

	m_commandList->ResolveSubresource(m_hdrResolved.Get(), 0, m_msaaRT.Get(), 0, HdrFormat);

	CD3DX12_RESOURCE_BARRIER afterResolve[3] = {
		CD3DX12_RESOURCE_BARRIER::Transition(m_msaaRT.Get(),
			D3D12_RESOURCE_STATE_RESOLVE_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET),
		CD3DX12_RESOURCE_BARRIER::Transition(m_hdrResolved.Get(),
			D3D12_RESOURCE_STATE_RESOLVE_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
		CD3DX12_RESOURCE_BARRIER::Transition(m_renderTargets[m_frameIndex].Get(),
			D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET) };
	m_commandList->ResourceBarrier(3, afterResolve);
	stamp("resolve");
	// ---- bloom ----
	const UINT sInc = m_srvInc;   // тот же тип дескрипторов CBV_SRV_UAV
	const UINT rInc = my_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

	m_commandList->SetGraphicsRootSignature(m_postRoot.Get());
	ID3D12DescriptorHeap* ph[] = { m_postSrvHeap.Get() };
	m_commandList->SetDescriptorHeaps(1, ph);
	m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	auto pass = [&](ID3D12Resource* dst, UINT rtvSlot, UINT srvSlot,
		ID3D12PipelineState* pso, UINT w, UINT h, PostCB cb)
		{
			CD3DX12_RESOURCE_BARRIER b1 = CD3DX12_RESOURCE_BARRIER::Transition(dst,
				D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
			m_commandList->ResourceBarrier(1, &b1);

			CD3DX12_CPU_DESCRIPTOR_HANDLE rtv(m_bloomRtvHeap->GetCPUDescriptorHandleForHeapStart(), rtvSlot, rInc);
			m_commandList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);

			D3D12_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0.0f, 1.0f };
			D3D12_RECT sc = { 0, 0, (LONG)w, (LONG)h };
			m_commandList->RSSetViewports(1, &vp);
			m_commandList->RSSetScissorRects(1, &sc);

			m_commandList->SetPipelineState(pso);
			m_commandList->SetGraphicsRoot32BitConstants(0, 8, &cb, 0);
			CD3DX12_GPU_DESCRIPTOR_HANDLE src(m_postSrvHeap->GetGPUDescriptorHandleForHeapStart(), srvSlot, sInc);
			m_commandList->SetGraphicsRootDescriptorTable(1, src);
			m_commandList->DrawInstanced(3, 1, 0, 0);

			CD3DX12_RESOURCE_BARRIER b2 = CD3DX12_RESOURCE_BARRIER::Transition(dst,
				D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
			m_commandList->ResourceBarrier(1, &b2);
		};

	const float threshold = 1.5f, knee = 0.5f;

	// 1. порог: HDR-сцена -> A[0]
	pass(m_bloomA[0].Get(), 0, 0, m_psoBright.Get(), m_bloomW[0], m_bloomH[0],
		{ { 1.0f / m_weight, 1.0f / m_height }, { 0, 0 }, threshold, knee, 0.0f, 1.0f });

	// 2. размытие и ступенчатое уменьшение
	for (UINT i = 0; i < BloomLevels; ++i)
	{
		const float tx = 1.0f / m_bloomW[i], ty = 1.0f / m_bloomH[i];
		pass(m_bloomB[i].Get(), BloomLevels + i, 1 + i, m_psoBlur.Get(), m_bloomW[i], m_bloomH[i],
			{ { tx, ty }, { 1, 0 }, 0, 0, 0, 1 });                       // A -> B, горизонталь
		pass(m_bloomA[i].Get(), i, 1 + BloomLevels + i, m_psoBlur.Get(), m_bloomW[i], m_bloomH[i],
			{ { tx, ty }, { 0, 1 }, 0, 0, 0, 1 });                       // B -> A, вертикаль
		if (i + 1 < BloomLevels)
			pass(m_bloomA[i + 1].Get(), i + 1, 1 + i, m_psoCopy.Get(), m_bloomW[i + 1], m_bloomH[i + 1],
				{ { tx, ty }, { 0, 0 }, 0, 0, 0, 1 });                   // A[i] -> A[i+1]
	}
	stamp("bloom");

	// ---- tone mapping + bloom: HDR + A[0..3] -> back buffer ----
	CD3DX12_CPU_DESCRIPTOR_HANDLE bbRtv(m_rtvHeap->GetCPUDescriptorHandleForHeapStart(),
		m_frameIndex, m_rtvDescriptorHeapSize);
	m_commandList->OMSetRenderTargets(1, &bbRtv, FALSE, nullptr);
	m_commandList->RSSetViewports(1, &m_viewport);
	m_commandList->RSSetScissorRects(1, &m_scissorRect);

	m_commandList->SetGraphicsRootSignature(m_tonemapRoot.Get());
	m_commandList->SetPipelineState(m_pipelineStateTonemap.Get());
	PostCB tm = { { 0, 0 }, { 0, 0 }, 0, 0, 0.6f, 1.0f };   // intensity 0.6, exposure 1.0
	m_commandList->SetGraphicsRoot32BitConstants(0, 8, &tm, 0);
	m_commandList->SetGraphicsRootDescriptorTable(1, m_postSrvHeap->GetGPUDescriptorHandleForHeapStart());
	m_commandList->DrawInstanced(3, 1, 0, 0);

	CD3DX12_RESOURCE_BARRIER toPresent = CD3DX12_RESOURCE_BARRIER::Transition(
		m_renderTargets[m_frameIndex].Get(),
		D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
	m_commandList->ResourceBarrier(1, &toPresent);

	m_commandList->ResolveQueryData(m_qHeap.Get(), D3D12_QUERY_TYPE_TIMESTAMP,
		0, m_stampCount, m_qRead.Get(), 0);

	m_commandList->Close();
}

void Game3::WaitforPreviousFrame()
{
	const UINT64 fence = m_fenceValue;
	m_commandQueue->Signal(m_fence.Get(), fence);
	m_fenceValue++;

	if (m_fence->GetCompletedValue() < fence)
	{
		m_fence->SetEventOnCompletion(fence, m_fenceEvent);
		WaitForSingleObject(m_fenceEvent, INFINITE);
	}
	m_frameIndex = m_swapChain->GetCurrentBackBufferIndex();
}

std::vector<UINT8> Game3::GetTextureData()
{
	const UINT rowPitch = TextureWidth * TexturePixelSize;
	std::vector<UINT8> data(rowPitch * TextureHeight);

	const UINT cell = 16;   // размер клетки в пикселях, 256 / 16 = 16 клеток

	for (UINT y = 0; y < TextureHeight; ++y)
		for (UINT x = 0; x < TextureWidth; ++x)
		{
			UINT i = y * rowPitch + x * TexturePixelSize;
			bool light = ((x / cell) + (y / cell)) % 2 == 0;
			UINT32 c = light ? 0xff : 0x50;
			data[i] = c; data[i + 1] = c; data[i + 2] = c; data[i + 3] = 0xff;
		}
	return data;
}

Game3::Mesh Game3::LoadObj(const std::wstring& path, std::vector<Vertex>& verts, std::vector<UINT32>& idx)
{
	using namespace DirectX;

	std::ifstream file(path);
	if (!file) throw std::runtime_error("OBJ file not found");

	std::vector<XMFLOAT3> pos, nrm;
	std::vector<XMFLOAT2> uvs;

	const UINT baseVertex = (UINT)verts.size();
	const UINT firstIndex = (UINT)idx.size();
	bool needNormals = false;
	std::map<std::tuple<int, int, int>, UINT32> cache;

	auto fix = [](int i, size_t count) { return i > 0 ? i - 1 : (int)count + i; };

	auto getVertex = [&](const std::string& tok) -> UINT32
		{
			int a[3] = { 0, 0, 0 };
			size_t start = 0;
			for (int k = 0; k < 3; ++k)
			{
				size_t slash = tok.find('/', start);
				std::string part = tok.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
				if (!part.empty()) a[k] = std::stoi(part);
				if (slash == std::string::npos) break;
				start = slash + 1;
			}

			auto key = std::make_tuple(a[0], a[1], a[2]);
			auto it = cache.find(key);
			if (it != cache.end()) return it->second;

			int ip = fix(a[0], pos.size());
			if (ip < 0 || ip >= (int)pos.size()) throw std::runtime_error("OBJ: bad vertex index");

			Vertex v{};                                         // <-- обнулено
			v.position = { pos[ip].x, pos[ip].y, -pos[ip].z };
			v.color = { 1.0f, 1.0f, 1.0f, 1.0f };
			v.uv = { 0.0f, 0.0f };
			if (a[1] != 0)
			{
				int it2 = fix(a[1], uvs.size());
				if (it2 < 0 || it2 >= (int)uvs.size()) throw std::runtime_error("OBJ: bad uv index");
				v.uv = { uvs[it2].x, 1.0f - uvs[it2].y };
			}
			if (a[2] != 0)
			{
				int in = fix(a[2], nrm.size());
				if (in < 0 || in >= (int)nrm.size()) throw std::runtime_error("OBJ: bad normal index");
				v.normal = { nrm[in].x, nrm[in].y, -nrm[in].z };
			}
			else needNormals = true;

			UINT32 local = (UINT32)(verts.size() - baseVertex);
			verts.push_back(v);
			cache[key] = local;
			return local;
		};

	std::string line;
	while (std::getline(file, line))
	{
		std::istringstream ss(line);
		std::string tag;
		ss >> tag;
		if (tag == "v") { float x, y, z; ss >> x >> y >> z; pos.push_back({ x, y, z }); }
		else if (tag == "vt") { float u, v;    ss >> u >> v;      uvs.push_back({ u, v }); }
		else if (tag == "vn") { float x, y, z; ss >> x >> y >> z; nrm.push_back({ x, y, z }); }
		else if (tag == "f")
		{
			std::vector<UINT32> face;
			std::string tok;
			while (ss >> tok) face.push_back(getVertex(tok));
			for (size_t i = 1; i + 1 < face.size(); ++i)
			{
				idx.push_back(face[0]);
				idx.push_back(face[i + 1]);                     // <-- порядок развёрнут из-за зеркала Z
				idx.push_back(face[i]);
			}
		}
	}
	if (verts.size() == baseVertex) throw std::runtime_error("OBJ is empty");

	XMFLOAT3 mn = { FLT_MAX, FLT_MAX, FLT_MAX }, mx = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
	for (size_t i = baseVertex; i < verts.size(); ++i)
	{
		const XMFLOAT3& p = verts[i].position;
		mn = { (std::min)(mn.x, p.x), (std::min)(mn.y, p.y), (std::min)(mn.z, p.z) };
		mx = { (std::max)(mx.x, p.x), (std::max)(mx.y, p.y), (std::max)(mx.z, p.z) };
	}
	float ext = (std::max)({ mx.x - mn.x, mx.y - mn.y, mx.z - mn.z });
	if (ext < 1e-6f) ext = 1.0f;
	XMFLOAT3 c = { (mn.x + mx.x) / 2, (mn.y + mx.y) / 2, (mn.z + mx.z) / 2 };
	for (size_t i = baseVertex; i < verts.size(); ++i)
	{
		XMFLOAT3& p = verts[i].position;
		p = { (p.x - c.x) / ext, (p.y - c.y) / ext, (p.z - c.z) / ext };
		m_modelHalf = { (mx.x - mn.x) / ext * 0.5f,
					(mx.y - mn.y) / ext * 0.5f,
					(mx.z - mn.z) / ext * 0.5f };
	}

	if (needNormals)
	{
		for (size_t i = baseVertex; i < verts.size(); ++i) verts[i].normal = { 0, 0, 0 };
		for (size_t i = firstIndex; i + 2 < idx.size(); i += 3)
		{
			Vertex& A = verts[baseVertex + idx[i]];
			Vertex& B = verts[baseVertex + idx[i + 1]];
			Vertex& C = verts[baseVertex + idx[i + 2]];
			XMVECTOR n = XMVector3Cross(XMLoadFloat3(&B.position) - XMLoadFloat3(&A.position),
				XMLoadFloat3(&C.position) - XMLoadFloat3(&A.position));
			for (Vertex* v : { &A, &B, &C })
				XMStoreFloat3(&v->normal, XMLoadFloat3(&v->normal) + n);
		}
		for (size_t i = baseVertex; i < verts.size(); ++i)
			XMStoreFloat3(&verts[i].normal, XMVector3Normalize(XMLoadFloat3(&verts[i].normal)));
	}

	// ---- касательные ----
	{
		const size_t n = verts.size() - baseVertex;
		std::vector<XMVECTOR> tan(n, XMVectorZero()), bit(n, XMVectorZero());

		for (size_t i = firstIndex; i + 2 < idx.size(); i += 3)
		{
			UINT32 ia = idx[i], ib = idx[i + 1], ic = idx[i + 2];
			const Vertex& A = verts[baseVertex + ia];
			const Vertex& B = verts[baseVertex + ib];
			const Vertex& C = verts[baseVertex + ic];

			XMVECTOR e1 = XMLoadFloat3(&B.position) - XMLoadFloat3(&A.position);
			XMVECTOR e2 = XMLoadFloat3(&C.position) - XMLoadFloat3(&A.position);
			float du1 = B.uv.x - A.uv.x, dv1 = B.uv.y - A.uv.y;
			float du2 = C.uv.x - A.uv.x, dv2 = C.uv.y - A.uv.y;
			float det = du1 * dv2 - du2 * dv1;
			if (fabsf(det) < 1e-12f) continue;
			float r = 1.0f / det;

			XMVECTOR T = (e1 * dv2 - e2 * dv1) * r;
			XMVECTOR Bv = (e2 * du1 - e1 * du2) * r;
			for (UINT32 id : { ia, ib, ic }) { tan[id] += T; bit[id] += Bv; }
		}

		for (size_t i = 0; i < n; ++i)
		{
			Vertex& v = verts[baseVertex + i];
			XMVECTOR N = XMLoadFloat3(&v.normal);
			XMVECTOR T = tan[i] - N * XMVector3Dot(N, tan[i]);          // Грам-Шмидт
			if (XMVectorGetX(XMVector3LengthSq(T)) < 1e-12f)            // вырожденный случай
			{
				T = XMVector3Cross(N, XMVectorSet(0, 1, 0, 0));
				if (XMVectorGetX(XMVector3LengthSq(T)) < 1e-12f) T = XMVectorSet(1, 0, 0, 0);
			}
			T = XMVector3Normalize(T);
			float w = XMVectorGetX(XMVector3Dot(XMVector3Cross(N, T), bit[i])) < 0.0f ? -1.0f : 1.0f;
			XMFLOAT3 t3; XMStoreFloat3(&t3, T);
			v.tangent = { t3.x, t3.y, t3.z, w };
		}
	}

	OutputDebugStringA(("OBJ: " + std::to_string(verts.size() - baseVertex) + " вершин, "
		+ std::to_string((idx.size() - firstIndex) / 3) + " треугольников\n").c_str());

	return { (UINT)idx.size() - firstIndex, firstIndex, (INT)baseVertex };
}

void Game3::SetNormalSlot(UINT k, const UINT8* px, int w, int h,
	std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& keepAlive)
{
	Microsoft::WRL::ComPtr<ID3D12Resource> tex, upload;
	CreateTextureWithMips(px, w, h, tex, upload);   // та же функция, что для обычных текстур

	D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
	srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;          // НЕ _SRGB: нормали это данные
	srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srv.Texture2D.MipLevels = (UINT)-1;
	CD3DX12_CPU_DESCRIPTOR_HANDLE slot(m_srvHeap->GetCPUDescriptorHandleForHeapStart(), 4 * k + 2, m_srvInc);
	my_device->CreateShaderResourceView(tex.Get(), &srv, slot);

	m_normalMaps.push_back(tex);
	keepAlive.push_back(upload);
}

std::vector<UINT8> Game3::GetNormalData()
{
	const int W = TextureWidth, H = TextureHeight, cell = 16;
	std::vector<UINT8> data(W * H * 4);

	auto height = [&](int x, int y)
		{
			x = (x % W + W) % W;  y = (y % H + H) % H;
			int dx = x % cell, dy = y % cell;
			int d = (std::min)((std::min)(dx, cell - 1 - dx), (std::min)(dy, cell - 1 - dy));
			return (std::min)(d, 3) / 3.0f;        // у шва 0, внутри клетки 1
		};

	const float strength = 2.0f;
	for (int y = 0; y < H; ++y)
		for (int x = 0; x < W; ++x)
		{
			float hx = height(x + 1, y) - height(x - 1, y);
			float hy = height(x, y + 1) - height(x, y - 1);
			DirectX::XMFLOAT3 n;
			DirectX::XMStoreFloat3(&n, DirectX::XMVector3Normalize(
				DirectX::XMVectorSet(-hx * strength, -hy * strength, 1.0f, 0.0f)));
			UINT8* p = &data[(y * W + x) * 4];
			p[0] = (UINT8)((n.x * 0.5f + 0.5f) * 255.0f);
			p[1] = (UINT8)((n.y * 0.5f + 0.5f) * 255.0f);
			p[2] = (UINT8)((n.z * 0.5f + 0.5f) * 255.0f);
			p[3] = 255;
		}
	return data;
}
void Game3::SetMRSlot(UINT k, const UINT8* px, int w, int h,
	std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& keepAlive)
{
	Microsoft::WRL::ComPtr<ID3D12Resource> tex, upload;
	CreateTextureWithMips(px, w, h, tex, upload, DXGI_FORMAT_R8G8B8A8_UNORM);   // НЕ sRGB

	D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
	srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srv.Texture2D.MipLevels = (UINT)-1;
	CD3DX12_CPU_DESCRIPTOR_HANDLE slot(m_srvHeap->GetCPUDescriptorHandleForHeapStart(), 4 * k + 3, m_srvInc);
	my_device->CreateShaderResourceView(tex.Get(), &srv, slot);

	m_mrMaps.push_back(tex);
	keepAlive.push_back(upload);
}

std::vector<UINT8> Game3::GetMRData()
{
	const int W = TextureWidth, H = TextureHeight, cell = 16;
	std::vector<UINT8> d(W * H * 4);
	for (int y = 0; y < H; ++y)
		for (int x = 0; x < W; ++x)
		{
			bool light = ((x / cell) + (y / cell)) % 2 == 0;
			UINT8* p = &d[(y * W + x) * 4];
			p[0] = 255;                    // R: AO
			p[1] = light ? 70 : 230;       // G: roughness
			p[2] = light ? 255 : 0;        // B: metallic
			p[3] = 255;
		}
	return d;
}

void Game3::CreateSsaoResources()
{
	using namespace DirectX;
	const UINT W = m_weight, H = m_height;
	CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_DEFAULT);

	auto makeRT = [&](DXGI_FORMAT fmt, const float c[4], Microsoft::WRL::ComPtr<ID3D12Resource>& r)
		{
			D3D12_CLEAR_VALUE cv = {};
			cv.Format = fmt;
			memcpy(cv.Color, c, sizeof(float) * 4);
			CD3DX12_RESOURCE_DESC d = CD3DX12_RESOURCE_DESC::Tex2D(fmt, W, H, 1, 1, 1, 0,
				D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
			my_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d,
				D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &cv, IID_PPV_ARGS(&r));
		};
	const float gclr[4] = { 0, 0, 1, 1000 };   // w = 1000: небо ничего не затеняет
	const float one[4] = { 1, 1, 1, 1 };
	makeRT(HdrFormat, gclr, m_gbuffer);
	makeRT(DXGI_FORMAT_R8_UNORM, one, m_ssaoRaw);
	makeRT(DXGI_FORMAT_R8_UNORM, one, m_ssaoBlur);

	// собственная (не MSAA) глубина prepass
	{
		D3D12_CLEAR_VALUE cv = {};
		cv.Format = DXGI_FORMAT_D32_FLOAT;
		cv.DepthStencil.Depth = 1.0f;
		CD3DX12_RESOURCE_DESC d = CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_D32_FLOAT, W, H, 1, 1, 1, 0,
			D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
		my_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d,
			D3D12_RESOURCE_STATE_DEPTH_WRITE, &cv, IID_PPV_ARGS(&m_ssaoDepth));
	}

	// кучи
	D3D12_DESCRIPTOR_HEAP_DESC rh = {};
	rh.NumDescriptors = 3; rh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
	my_device->CreateDescriptorHeap(&rh, IID_PPV_ARGS(&m_ssaoRtvHeap));

	D3D12_DESCRIPTOR_HEAP_DESC dh = {};
	dh.NumDescriptors = 1; dh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
	my_device->CreateDescriptorHeap(&dh, IID_PPV_ARGS(&m_ssaoDsvHeap));

	D3D12_DESCRIPTOR_HEAP_DESC sh = {};
	sh.NumDescriptors = 2; sh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
	sh.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
	my_device->CreateDescriptorHeap(&sh, IID_PPV_ARGS(&m_ssaoSrvHeap));

	// RTV: 0 gbuffer, 1 raw, 2 blur
	ID3D12Resource* rts[3] = { m_gbuffer.Get(), m_ssaoRaw.Get(), m_ssaoBlur.Get() };
	for (UINT i = 0; i < 3; ++i)
	{
		CD3DX12_CPU_DESCRIPTOR_HANDLE h(m_ssaoRtvHeap->GetCPUDescriptorHandleForHeapStart(), i, m_rtvDescriptorHeapSize);
		my_device->CreateRenderTargetView(rts[i], nullptr, h);
	}
	my_device->CreateDepthStencilView(m_ssaoDepth.Get(), nullptr, m_ssaoDsvHeap->GetCPUDescriptorHandleForHeapStart());

	auto srv = [&](ID3D12Resource* r, DXGI_FORMAT f, ID3D12DescriptorHeap* heap, UINT slot)
		{
			D3D12_SHADER_RESOURCE_VIEW_DESC s = {};
			s.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
			s.Format = f;
			s.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
			s.Texture2D.MipLevels = 1;
			CD3DX12_CPU_DESCRIPTOR_HANDLE h(heap->GetCPUDescriptorHandleForHeapStart(), slot, m_srvInc);
			my_device->CreateShaderResourceView(r, &s, h);
		};
	srv(m_gbuffer.Get(), HdrFormat, m_ssaoSrvHeap.Get(), 0);
	srv(m_ssaoRaw.Get(), DXGI_FORMAT_R8_UNORM, m_ssaoSrvHeap.Get(), 1);
	srv(m_ssaoBlur.Get(), DXGI_FORMAT_R8_UNORM, m_srvHeap.Get(), 4 * MaxTextures);   // для PSMain (t4)

	// константный буфер + ядро (считается один раз)
	{
		const UINT size = (sizeof(SsaoCB) + 255) & ~255u;
		CD3DX12_HEAP_PROPERTIES up(D3D12_HEAP_TYPE_UPLOAD);
		CD3DX12_RESOURCE_DESC rd = CD3DX12_RESOURCE_DESC::Buffer(size);
		my_device->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &rd,
			D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&m_ssaoCB));
		CD3DX12_RANGE rr(0, 0);
		m_ssaoCB->Map(0, &rr, reinterpret_cast<void**>(&m_ssaoCBMapped));
		memset(m_ssaoCBMapped, 0, sizeof(SsaoCB));

		for (int k = 0; k < 16; ++k)
		{
			XMVECTOR v = XMVector3Normalize(XMVectorSet(Rnd(-1, 1), Rnd(-1, 1), Rnd(0.05f, 1), 0));
			float s = k / 16.0f;
			s = 0.1f + 0.9f * s * s;                        // больше точек возле центра
			v = v * (Rnd(0.2f, 1.0f) * s);
			XMStoreFloat4(&m_ssaoCBMapped->kernel[k], v);
		}
		m_ssaoCBMapped->screen = { (float)W, (float)H, 0, 0 };
	}
}
void Game3::CreateIbl()
{
	using Microsoft::WRL::ComPtr;
	CD3DX12_HEAP_PROPERTIES hp(D3D12_HEAP_TYPE_DEFAULT);

	// ---- ресурсы ----
	auto makeTex = [&](DXGI_FORMAT fmt, UINT size, UINT arr, UINT mips, ComPtr<ID3D12Resource>& r)
		{
			CD3DX12_RESOURCE_DESC d = CD3DX12_RESOURCE_DESC::Tex2D(fmt, size, size, (UINT16)arr, (UINT16)mips,
				1, 0, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
			my_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d,
				D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&r));
		};
	makeTex(HdrFormat, EnvSize, 6, 1, m_envCube);
	makeTex(HdrFormat, IrrSize, 6, 1, m_irrCube);
	makeTex(HdrFormat, EnvSize, 6, EnvMips, m_prefCube);
	makeTex(DXGI_FORMAT_R16G16_FLOAT, LutSize, 1, 1, m_brdfLut);

	// ---- RTV: env 0..5, irr 6..11, pref 12 + mip*6 + face, lut в конце ----
	const UINT rtvLut = 12 + 6 * EnvMips;
	D3D12_DESCRIPTOR_HEAP_DESC rh = {};
	rh.NumDescriptors = rtvLut + 1;
	rh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
	my_device->CreateDescriptorHeap(&rh, IID_PPV_ARGS(&m_iblRtvHeap));

	auto rtvAt = [&](ID3D12Resource* r, DXGI_FORMAT f, UINT slot, UINT mip, UINT face, bool arr)
		{
			D3D12_RENDER_TARGET_VIEW_DESC v = {};
			v.Format = f;
			if (arr)
			{
				v.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
				v.Texture2DArray.MipSlice = mip;
				v.Texture2DArray.FirstArraySlice = face;
				v.Texture2DArray.ArraySize = 1;
			}
			else
			{
				v.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
			}
			CD3DX12_CPU_DESCRIPTOR_HANDLE h(m_iblRtvHeap->GetCPUDescriptorHandleForHeapStart(), slot, m_rtvDescriptorHeapSize);
			my_device->CreateRenderTargetView(r, &v, h);
		};
	for (UINT f = 0; f < 6; ++f)
	{
		rtvAt(m_envCube.Get(), HdrFormat, f, 0, f, true);
		rtvAt(m_irrCube.Get(), HdrFormat, 6 + f, 0, f, true);
		for (UINT m = 0; m < EnvMips; ++m)
			rtvAt(m_prefCube.Get(), HdrFormat, 12 + m * 6 + f, m, f, true);
	}
	rtvAt(m_brdfLut.Get(), DXGI_FORMAT_R16G16_FLOAT, rtvLut, 0, 0, false);

	// ---- SRV: куча генерации (env) и основная куча (irr, pref, lut) ----
	D3D12_DESCRIPTOR_HEAP_DESC gh = {};
	gh.NumDescriptors = 1;
	gh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
	gh.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
	my_device->CreateDescriptorHeap(&gh, IID_PPV_ARGS(&m_iblGenHeap));

	auto cubeSrv = [&](ID3D12Resource* r, UINT mips, ID3D12DescriptorHeap* heap, UINT slot)
		{
			D3D12_SHADER_RESOURCE_VIEW_DESC s = {};
			s.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
			s.Format = HdrFormat;
			s.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
			s.TextureCube.MostDetailedMip = 0;
			s.TextureCube.MipLevels = mips;
			CD3DX12_CPU_DESCRIPTOR_HANDLE h(heap->GetCPUDescriptorHandleForHeapStart(), slot, m_srvInc);
			my_device->CreateShaderResourceView(r, &s, h);
		};
	const UINT iblBase = 4 * MaxTextures + 1;
	cubeSrv(m_envCube.Get(), 1, m_iblGenHeap.Get(), 0);
	cubeSrv(m_irrCube.Get(), 1, m_srvHeap.Get(), iblBase);
	cubeSrv(m_prefCube.Get(), EnvMips, m_srvHeap.Get(), iblBase + 1);
	{
		D3D12_SHADER_RESOURCE_VIEW_DESC s = {};
		s.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		s.Format = DXGI_FORMAT_R16G16_FLOAT;
		s.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		s.Texture2D.MipLevels = 1;
		CD3DX12_CPU_DESCRIPTOR_HANDLE h(m_srvHeap->GetCPUDescriptorHandleForHeapStart(), iblBase + 2, m_srvInc);
		my_device->CreateShaderResourceView(m_brdfLut.Get(), &s, h);
	}

	// ---- root signature генерации: 16 констант (b0) + 1 SRV (t0) ----
	{
		CD3DX12_DESCRIPTOR_RANGE1 rg;
		rg.Init(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, D3D12_DESCRIPTOR_RANGE_FLAG_DATA_VOLATILE);
		CD3DX12_ROOT_PARAMETER1 p[2];
		p[0].InitAsConstants(16, 0, 0, D3D12_SHADER_VISIBILITY_PIXEL);
		p[1].InitAsDescriptorTable(1, &rg, D3D12_SHADER_VISIBILITY_PIXEL);

		D3D12_STATIC_SAMPLER_DESC ss = {};
		ss.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
		ss.AddressU = ss.AddressV = ss.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
		ss.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
		ss.MaxLOD = D3D12_FLOAT32_MAX;
		ss.ShaderRegister = 0;
		ss.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

		CD3DX12_VERSIONED_ROOT_SIGNATURE_DESC d;
		d.Init_1_1(2, p, 1, &ss, D3D12_ROOT_SIGNATURE_FLAG_NONE);
		ComPtr<ID3DBlob> sig, err;
		if (FAILED(D3D12SerializeVersionedRootSignature(&d, &sig, &err)))
		{
			if (err) OutputDebugStringA((char*)err->GetBufferPointer());
			throw std::runtime_error("IBL root serialize failed");
		}
		my_device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&m_iblRoot));
	}

	// ---- шейдеры и PSO ----
#if defined(_DEBUG)
	UINT cf = D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
	UINT cf = 0;
#endif
	auto comp = [&](const char* entry, const char* target, ComPtr<ID3DBlob>& b)
		{
			ComPtr<ID3DBlob> errs;
			HRESULT h = D3DCompileFromFile(GetAssettsFullPath(L"ibl.hlsl").c_str(),
				nullptr, nullptr, entry, target, cf, 0, &b, &errs);
			if (FAILED(h))
			{
				if (errs) OutputDebugStringA((char*)errs->GetBufferPointer());
				throw std::runtime_error(std::string("ibl compile failed: ") + entry);
			}
		};
	ComPtr<ID3DBlob> vs, psEnv, psIrr, psPref, psLut;
	comp("VSFull", "vs_5_0", vs);
	comp("PSEnv", "ps_5_0", psEnv);
	comp("PSIrr", "ps_5_0", psIrr);
	comp("PSPref", "ps_5_0", psPref);
	comp("PSLut", "ps_5_0", psLut);

	auto makePso = [&](ID3DBlob* ps, DXGI_FORMAT fmt, ComPtr<ID3D12PipelineState>& out)
		{
			D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
			pd.pRootSignature = m_iblRoot.Get();
			pd.VS = CD3DX12_SHADER_BYTECODE(vs.Get());
			pd.PS = CD3DX12_SHADER_BYTECODE(ps);
			pd.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
			pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
			pd.BlendState = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
			pd.DepthStencilState.DepthEnable = FALSE;
			pd.DepthStencilState.StencilEnable = FALSE;
			pd.SampleMask = UINT_MAX;
			pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
			pd.NumRenderTargets = 1;
			pd.RTVFormats[0] = fmt;
			pd.SampleDesc.Count = 1;
			pd.DSVFormat = DXGI_FORMAT_UNKNOWN;
			if (FAILED(my_device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&out))))
				throw std::runtime_error("IBL PSO failed");
		};
	makePso(psEnv.Get(), HdrFormat, m_psoEnv);
	makePso(psIrr.Get(), HdrFormat, m_psoIrr);
	makePso(psPref.Get(), HdrFormat, m_psoPref);
	makePso(psLut.Get(), DXGI_FORMAT_R16G16_FLOAT, m_psoLut);

	// ---- запись проходов ----
	struct IblCB { float right[4], up[4], fwd[4], prm[4]; };
	struct Face { float r[3], u[3], f[3]; };
	static const Face faces[6] = {
		{ { 0, 0,-1}, {0, 1, 0}, { 1, 0, 0} },   // +X
		{ { 0, 0, 1}, {0, 1, 0}, {-1, 0, 0} },   // -X
		{ { 1, 0, 0}, {0, 0,-1}, { 0, 1, 0} },   // +Y
		{ { 1, 0, 0}, {0, 0, 1}, { 0,-1, 0} },   // -Y
		{ { 1, 0, 0}, {0, 1, 0}, { 0, 0, 1} },   // +Z
		{ {-1, 0, 0}, {0, 1, 0}, { 0, 0,-1} },   // -Z
	};
	auto faceCB = [&](int f, float rough)
		{
			IblCB c = {};
			for (int k = 0; k < 3; ++k) { c.right[k] = faces[f].r[k]; c.up[k] = faces[f].u[k]; c.fwd[k] = faces[f].f[k]; }
			c.prm[0] = rough;
			return c;
		};

	auto toRT = [&](ID3D12Resource* r)
		{
			auto b = CD3DX12_RESOURCE_BARRIER::Transition(r,
				D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
			m_commandList->ResourceBarrier(1, &b);
		};
	auto toSRV = [&](ID3D12Resource* r)
		{
			auto b = CD3DX12_RESOURCE_BARRIER::Transition(r,
				D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
			m_commandList->ResourceBarrier(1, &b);
		};
	auto draw = [&](UINT rtvSlot, UINT size, const IblCB& cb)
		{
			CD3DX12_CPU_DESCRIPTOR_HANDLE rtv(m_iblRtvHeap->GetCPUDescriptorHandleForHeapStart(), rtvSlot, m_rtvDescriptorHeapSize);
			m_commandList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
			D3D12_VIEWPORT vp = { 0, 0, (float)size, (float)size, 0.0f, 1.0f };
			D3D12_RECT sc = { 0, 0, (LONG)size, (LONG)size };
			m_commandList->RSSetViewports(1, &vp);
			m_commandList->RSSetScissorRects(1, &sc);
			m_commandList->SetGraphicsRoot32BitConstants(0, 16, &cb, 0);
			m_commandList->DrawInstanced(3, 1, 0, 0);
		};

	m_commandList->SetGraphicsRootSignature(m_iblRoot.Get());
	ID3D12DescriptorHeap* heaps[] = { m_iblGenHeap.Get() };
	m_commandList->SetDescriptorHeaps(1, heaps);
	m_commandList->SetGraphicsRootDescriptorTable(1, m_iblGenHeap->GetGPUDescriptorHandleForHeapStart());
	m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

	// 1. окружение из неба
	toRT(m_envCube.Get());
	m_commandList->SetPipelineState(m_psoEnv.Get());
	for (UINT f = 0; f < 6; ++f) draw(f, EnvSize, faceCB(f, 0));
	toSRV(m_envCube.Get());

	// 2. irradiance
	toRT(m_irrCube.Get());
	m_commandList->SetPipelineState(m_psoIrr.Get());
	for (UINT f = 0; f < 6; ++f) draw(6 + f, IrrSize, faceCB(f, 0));
	toSRV(m_irrCube.Get());

	// 3. prefilter по мипам
	toRT(m_prefCube.Get());
	m_commandList->SetPipelineState(m_psoPref.Get());
	for (UINT m = 0; m < EnvMips; ++m)
	{
		const float rough = (float)m / (float)(EnvMips - 1);
		const UINT size = (std::max)(1u, EnvSize >> m);
		for (UINT f = 0; f < 6; ++f) draw(12 + m * 6 + f, size, faceCB(f, rough));
	}
	toSRV(m_prefCube.Get());

	// 4. BRDF LUT
	toRT(m_brdfLut.Get());
	m_commandList->SetPipelineState(m_psoLut.Get());
	draw(rtvLut, LutSize, faceCB(0, 0));
	toSRV(m_brdfLut.Get());
}

bool Game3::LoadGltf(const std::string& path, SkinnedModel& out)
{

	cgltf_options opt = {};
	cgltf_data* d = nullptr;
	if (cgltf_parse_file(&opt, path.c_str(), &d) != cgltf_result_success)
		return false;

	if (cgltf_load_buffers(&opt, d, path.c_str()) != cgltf_result_success)
	{
		cgltf_free(d);
		return false;
	}

	if (d->skins_count == 0 || d->meshes_count == 0) { cgltf_free(d); return false; }
	cgltf_skin* skin = &d->skins[0];

	
	std::cout << "GLTF: мешей " << d->meshes_count
		<< ", примитивов в первом " << d->meshes[0].primitives_count
		<< ", узлов " << d->nodes_count
		<< std::endl;

	// ---- кости ----
	const size_t nb = skin->joints_count;
	out.bones.resize(nb);

	auto jointIndex = [&](const cgltf_node* n) -> int
		{
			for (size_t i = 0; i < nb; ++i) if (skin->joints[i] == n) return (int)i;
			return -1;
		};

	for (size_t i = 0; i < nb; ++i)
	{
		cgltf_node* n = skin->joints[i];
		Bone& b = out.bones[i];
		b.name = n->name ? n->name : "bone";
		b.parent = n->parent ? jointIndex(n->parent) : -1;
		if (n->has_translation) b.t = { n->translation[0], n->translation[1], -n->translation[2] };
		if (n->has_rotation)    b.r = { -n->rotation[0], -n->rotation[1], n->rotation[2], n->rotation[3] };
		if (n->has_scale)       b.s = { n->scale[0], n->scale[1], n->scale[2] };   // масштаб не меняется

		float m[16];
		cgltf_accessor_read_float(skin->inverse_bind_matrices, i, m, 16);
		memcpy(&b.invBind, m, sizeof(m));
		b.invBind._13 = -b.invBind._13;
		b.invBind._23 = -b.invBind._23;
		b.invBind._31 = -b.invBind._31;
		b.invBind._32 = -b.invBind._32;
		b.invBind._34 = -b.invBind._34;
		b.invBind._43 = -b.invBind._43;       // glTF: column-major, то есть так же, как XMFLOAT4X4 после транспонирования (см. ниже)
	}
	cgltf_node* root = skin->joints[0];
	for (cgltf_node* p = root->parent; p; p = p->parent)
	{
		std::cout << "Родитель скелета: " << (p->name ? p->name : "?")
			<< ", T(" << std::fixed << std::setprecision(2)
			<< p->translation[0] << " " << p->translation[1] << " " << p->translation[2]
			<< ") R("
			<< p->rotation[0] << " " << p->rotation[1] << " "
			<< p->rotation[2] << " " << p->rotation[3]
			<< ") S("
			<< p->scale[0] << " " << p->scale[1] << " " << p->scale[2]
			<< ")\n";
	}
	// ---- меш: все примитивы со скиннингом ----
	for (size_t mi = 0; mi < d->meshes_count; ++mi)
		for (size_t pi = 0; pi < d->meshes[mi].primitives_count; ++pi)
		{
			cgltf_primitive* prim = &d->meshes[mi].primitives[pi];
			cgltf_accessor* aPos = nullptr, * aNrm = nullptr, * aUv = nullptr, * aJ = nullptr, * aW = nullptr;
			for (size_t i = 0; i < prim->attributes_count; ++i)
			{
				cgltf_attribute& a = prim->attributes[i];
				if (a.type == cgltf_attribute_type_position) aPos = a.data;
				else if (a.type == cgltf_attribute_type_normal) aNrm = a.data;
				else if (a.type == cgltf_attribute_type_texcoord && a.index == 0) aUv = a.data;
				else if (a.type == cgltf_attribute_type_joints && a.index == 0) aJ = a.data;
				else if (a.type == cgltf_attribute_type_weights && a.index == 0) aW = a.data;
			}
			std::cout << "\n===== FOX PRIMITIVE =====\n";

			std::cout << "Mesh: " << mi << "\n";
			std::cout << "Primitive: " << pi << "\n";

			std::cout << "Primitive type: " << prim->type << "\n";
			std::cout << "Has indices: " << (prim->indices != nullptr) << "\n";
			std::cout << "Has joints: " << (aJ != nullptr) << "\n";
			std::cout << "Has weights: " << (aW != nullptr) << "\n";
			std::cout << "Vertex count: " << (aPos ? aPos->count : 0) << "\n";

			std::cout << "========================\n";
			if (!aPos || !aJ || !aW) continue;      // без скиннинга пропускаем

			const size_t base = out.verts.size();
			out.verts.resize(base + aPos->count);
			for (size_t i = 0; i < aPos->count; ++i)
			{
				SkinVertex& v = out.verts[base + i];
				float p[3] = {}, n[3] = { 0, 1, 0 }, t[2] = {};
				cgltf_accessor_read_float(aPos, i, p, 3);
				if (aNrm) cgltf_accessor_read_float(aNrm, i, n, 3);
				if (aUv)  cgltf_accessor_read_float(aUv, i, t, 2);
				cgltf_uint j[4] = {}; float w[4] = {};
				cgltf_accessor_read_uint(aJ, i, j, 4);
				cgltf_accessor_read_float(aW, i, w, 4);

				v.position = { p[0], p[1], -p[2] };
				v.normal = { n[0], n[1], -n[2] };
				v.uv = { t[0], t[1] };
				float sum = w[0] + w[1] + w[2] + w[3];
				if (sum < 1e-6f) { w[0] = 1; sum = 1; }
				for (int k = 0; k < 4; ++k) { v.bones[k] = (UINT16)j[k]; v.weights[k] = w[k] / sum; }
			}

			if (prim->indices)
			{
				const size_t ib = out.idx.size();

				out.idx.resize(ib + prim->indices->count);

				for (size_t i = 0; i + 2 < prim->indices->count; i += 3)
				{
					UINT32 a0 = (UINT32)cgltf_accessor_read_index(
						prim->indices, i) + (UINT32)base;

					UINT32 a1 = (UINT32)cgltf_accessor_read_index(
						prim->indices, i + 1) + (UINT32)base;

					UINT32 a2 = (UINT32)cgltf_accessor_read_index(
						prim->indices, i + 2) + (UINT32)base;

					out.idx[ib + i] = a0;
					out.idx[ib + i + 1] = a2;
					out.idx[ib + i + 2] = a1;
				}
			}
			else
			{
				// Неиндексированная геометрия

				const size_t count = aPos->count;

				if (count % 3 != 0)
					continue;

				const size_t ib = out.idx.size();

				out.idx.resize(ib + count);

				for (UINT32 i = 0; i < count; i += 3)
				{
					out.idx[ib + i] = (UINT32)(base + i);
					out.idx[ib + i + 1] = (UINT32)(base + i + 2);
					out.idx[ib + i + 2] = (UINT32)(base + i + 1);
				}
			}
		}
	if (out.verts.empty()) { cgltf_free(d); return false; }

	// индексы
	

	// ---- первый клип ----
	if (d->animations_count > 0)
	{
		for (size_t ai = 0; ai < d->animations_count; ++ai)
		{
		  cgltf_animation& a = d->animations[ai];
		   AnimClip& clip = out.clips.emplace_back();
		   clip.name = a.name ? a.name : "clip";
		   clip.tracks.resize(nb);

		   for (size_t c = 0; c < a.channels_count; ++c)
		   {
			  cgltf_animation_channel& ch = a.channels[c];
			  int bi = jointIndex(ch.target_node);
			  if (bi < 0) continue;
			  cgltf_accessor* tin = ch.sampler->input;
			  cgltf_accessor* tout = ch.sampler->output;
			  BoneTrack& tr = clip.tracks[bi];

			  for (size_t k = 0; k < tin->count; ++k)
			  {
				 float time = 0, val[4] = {};
				 cgltf_accessor_read_float(tin, k, &time, 1);
				 clip.duration = (std::max)(clip.duration, time);

				 if (ch.target_path == cgltf_animation_path_type_translation)
				 {
					cgltf_accessor_read_float(tout, k, val, 3);
					tr.pos.push_back({ time, { val[0], val[1], -val[2] } });
				 }
				 else if (ch.target_path == cgltf_animation_path_type_rotation)
				 {
					cgltf_accessor_read_float(tout, k, val, 4);
					tr.rot.push_back({ time, { -val[0], -val[1], val[2], val[3] } });
				 }
				 else if (ch.target_path == cgltf_animation_path_type_scale)
				 {
					cgltf_accessor_read_float(tout, k, val, 3);
					tr.scale.push_back({ time, { val[0], val[1], val[2] } });
				 }
			  }
		   }
	   }
	}
	if (d->materials_count > 0)
	{
		cgltf_texture_view& tv = d->materials[0].pbr_metallic_roughness.base_color_texture;
		if (tv.texture && tv.texture->image && tv.texture->image->buffer_view)
		{
			cgltf_buffer_view* bv = tv.texture->image->buffer_view;
			const unsigned char* data = (const unsigned char*)bv->buffer->data + bv->offset;
			out.texData.assign(data, data + bv->size);       // PNG/JPG байты
		}
	}

	cgltf_free(d);
	return true;
}

void Game3::EvaluatePose(const SkinnedModel& m, const AnimClip* clip, float time,
	std::vector<DirectX::XMFLOAT4X4>& skin)
{
	using namespace DirectX;
	const size_t nb = m.bones.size();
	skin.resize(nb);
	std::vector<XMMATRIX> global(nb);

	// зацикливание
	if (clip && clip->duration > 0.0f)
		time = fmodf(time, clip->duration);

	for (size_t i = 0; i < nb; ++i)       // родитель всегда раньше ребёнка
	{
		const Bone& b = m.bones[i];

		// локальная поза: по умолчанию поза покоя, клип перезаписывает те каналы, что в нём есть
		XMVECTOR T = XMLoadFloat3(&b.t);
		XMVECTOR R = XMLoadFloat4(&b.r);
		XMVECTOR S = XMLoadFloat3(&b.s);

		if (clip && i < clip->tracks.size())
		{
			const BoneTrack& tr = clip->tracks[i];
			size_t a, c; float f;
			if (!tr.pos.empty())
			{
				FindKeys(tr.pos, time, a, c, f);
				T = XMVectorLerp(XMLoadFloat3(&tr.pos[a].value), XMLoadFloat3(&tr.pos[c].value), f);
			}
			if (!tr.rot.empty())
			{
				FindKeys(tr.rot, time, a, c, f);
				R = XMQuaternionSlerp(XMLoadFloat4(&tr.rot[a].value), XMLoadFloat4(&tr.rot[c].value), f);
			}
			if (!tr.scale.empty())
			{
				FindKeys(tr.scale, time, a, c, f);
				S = XMVectorLerp(XMLoadFloat3(&tr.scale[a].value), XMLoadFloat3(&tr.scale[c].value), f);
			}
		}

		XMMATRIX local = XMMatrixScalingFromVector(S)
			* XMMatrixRotationQuaternion(XMQuaternionNormalize(R))
			* XMMatrixTranslationFromVector(T);

		global[i] = (b.parent >= 0) ? local * global[b.parent] : local;

		XMStoreFloat4x4(&skin[i], XMLoadFloat4x4(&b.invBind) * global[i]);
	}
}

void Game3::TestBindPose(const SkinnedModel& m)
{
	using namespace DirectX;

	std::vector<XMFLOAT4X4> skin;
	EvaluatePose(m, nullptr, 0.0f, skin);

	float worst = 0.0f;

	for (const XMFLOAT4X4& s : skin)
	{
		const float* p = &s._11;

		for (int k = 0; k < 16; ++k)
		{
			worst = (std::max)(
				worst,
				fabsf(p[k] - ((k % 5 == 0) ? 1.0f : 0.0f))
				);
		}
	}

	std::cout << "BindPose: макс. отклонение от единичной = "
		<< worst
		<< (worst < 1e-3f ? " (OK)" : " (ОШИБКА)")
		<< std::endl;
}

void Game3::SampleClip(const SkinnedModel& m, const AnimClip* clip, float time,
	std::vector<LocalPose>& out)
{
	using namespace DirectX;
	const size_t nb = m.bones.size();
	out.resize(nb);
	if (clip && clip->duration > 0.0f) time = fmodf(time, clip->duration);

	for (size_t i = 0; i < nb; ++i)
	{
		const Bone& b = m.bones[i];
		XMVECTOR T = XMLoadFloat3(&b.t), R = XMLoadFloat4(&b.r), S = XMLoadFloat3(&b.s);
		if (clip && i < clip->tracks.size())
		{
			const BoneTrack& tr = clip->tracks[i];
			size_t a, c; float f;
			if (!tr.pos.empty()) { FindKeys(tr.pos, time, a, c, f);   T = XMVectorLerp(XMLoadFloat3(&tr.pos[a].value), XMLoadFloat3(&tr.pos[c].value), f); }
			if (!tr.rot.empty()) { FindKeys(tr.rot, time, a, c, f);   R = XMQuaternionSlerp(XMLoadFloat4(&tr.rot[a].value), XMLoadFloat4(&tr.rot[c].value), f); }
			if (!tr.scale.empty()) { FindKeys(tr.scale, time, a, c, f); S = XMVectorLerp(XMLoadFloat3(&tr.scale[a].value), XMLoadFloat3(&tr.scale[c].value), f); }
		}
		XMStoreFloat3(&out[i].t, T); XMStoreFloat4(&out[i].r, R); XMStoreFloat3(&out[i].s, S);
	}
}
void Game3::PoseToSkin(const SkinnedModel& m, const std::vector<LocalPose>& pose,
	std::vector<DirectX::XMFLOAT4X4>& skin)
{
	using namespace DirectX;
	const size_t nb = m.bones.size();
	skin.resize(nb);
	std::vector<XMMATRIX> global(nb);
	for (size_t i = 0; i < nb; ++i)
	{
		XMMATRIX local = XMMatrixScalingFromVector(XMLoadFloat3(&pose[i].s))
			* XMMatrixRotationQuaternion(XMQuaternionNormalize(XMLoadFloat4(&pose[i].r)))
			* XMMatrixTranslationFromVector(XMLoadFloat3(&pose[i].t));
		global[i] = (m.bones[i].parent >= 0) ? local * global[m.bones[i].parent] : local;
		XMStoreFloat4x4(&skin[i], XMLoadFloat4x4(&m.bones[i].invBind) * global[i]);
	}
}

void Game3::ComputeGlobals(const SkinnedModel& m, const std::vector<LocalPose>& pose,
	std::vector<DirectX::XMMATRIX>& G)
{
	using namespace DirectX;
	G.resize(m.bones.size());
	for (size_t i = 0; i < m.bones.size(); ++i)
	{
		XMMATRIX L = XMMatrixScalingFromVector(XMLoadFloat3(&pose[i].s))
			* XMMatrixRotationQuaternion(XMQuaternionNormalize(XMLoadFloat4(&pose[i].r)))
			* XMMatrixTranslationFromVector(XMLoadFloat3(&pose[i].t));
		G[i] = (m.bones[i].parent >= 0) ? L * G[m.bones[i].parent] : L;
	}
}

//float Game3::GroundHeight(float x, float z)
//{
//	float bestY = -1.0f;   // пол
//	// Пройтись по всем объектам (куб, шар, пол)
//	for (const SceneObject& o : m_objects) {
//		if (o.meshId == 2) continue;   // пол уже учтён
//		// Для куба: AABB под точкой (x, z)
//		if (o.meshId == 0) {
//			float h = o.scale * 0.5f;
//			if (x >= o.pos.x - h && x <= o.pos.x + h &&
//				z >= o.pos.z - h && z <= o.pos.z + h) {
//				float top = o.pos.y + h;
//				if (top > bestY) bestY = top;
//			}
//		}
//		// Для шара: sphere test
//		else if (o.meshId == 1) {
//			float dx = x - o.pos.x, dz = z - o.pos.z;
//			float r2 = o.scale * o.scale - dx * dx - dz * dz;
//			if (r2 > 0) {
//				float top = o.pos.y + sqrtf(r2);
//				if (top > bestY) bestY = top;
//			}
//		}
//	}
//	return bestY;
//}

void Game3::ApplyFootIK(std::vector<LocalPose>& pose, const DirectX::XMMATRIX& objModel, float dt)
{
	using namespace DirectX;
	if (m_hips < 0 || m_ikLegL.end < 0 || m_ikLegR.end < 0) return;

	XMMATRIX inv = XMMatrixInverse(nullptr, objModel);
	std::vector<XMMATRIX> G;
	ComputeGlobals(m_skinModel, pose, G);

	// 1. Стопы в мире + смещение до земли
	XMVECTOR footW[2]; float off[2];
	const IKChain* legs[2] = { &m_ikLegL, &m_ikLegR };
	for (int k = 0; k < 2; ++k)
	{
		footW[k] = XMVector3TransformCoord(G[legs[k]->end].r[3], objModel);
		float gy = GroundHeight(XMVectorGetX(footW[k]), XMVectorGetZ(footW[k]));
		off[k] = (gy + m_footHeight) - XMVectorGetY(footW[k]);
	}

	// 2. Pelvis drop (только вниз)
	float drop = (std::min)((std::min)(off[0], off[1]), 0.0f);
	m_pelvisDropSmooth += (drop - m_pelvisDropSmooth) * (std::min)(1.0f, 10.0f * dt);

	XMVECTOR dropModel = XMVector3TransformNormal(XMVectorSet(0, m_pelvisDropSmooth, 0, 0), inv);
	XMVECTOR t = XMLoadFloat3(&pose[m_hips].t) + dropModel;
	XMStoreFloat3(&pose[m_hips].t, t);

	// Пересчёт G после сдвига таза (иначе G[end] устарел)
	ComputeGlobals(m_skinModel, pose, G);

	// 3. Foot IK — по одной ноге
	// Ноги сиблинги (общий родитель Hip, но не друг друга),
	// поэтому SolveTwoBoneIK(legL) не меняет G[legR.*] — пересчёт между итерациями НЕ нужен.
	for (int k = 0; k < 2; ++k)
	{
		XMVECTOR footNow = XMVector3TransformCoord(G[legs[k]->end].r[3], objModel);
		float gy = GroundHeight(XMVectorGetX(footNow), XMVectorGetZ(footNow)) + m_footHeight;
		XMVECTOR targetW = XMVectorSetY(footNow, gy);

		// Вес падает, когда стопа поднята анимацией (шаг)
		float lift = XMVectorGetY(footNow) - gy;
		float w = std::clamp(1.0f - lift / 0.15f, 0.0f, 1.0f);

		IKChain ik = *legs[k];
		XMStoreFloat3(&ik.target, XMVector3TransformCoord(targetW, inv));

		XMVECTOR A = G[ik.root].r[3], B = G[ik.mid].r[3], C = G[ik.end].r[3];
		XMStoreFloat3(&ik.pole, B - (A + C) * 0.5f);
		ik.weight = w;

		// Передаём G. Внутри SolveTwoBoneIK пересчитает G только для root/mid/end этой ноги.
		SolveTwoBoneIK(m_skinModel, pose, ik, G);
	}
}
int Game3::FindBone(const SkinnedModel& m, const char* name)
{
	for (size_t i = 0; i < m.bones.size(); ++i)
		if (m.bones[i].name.find(name) != std::string::npos) return (int)i;
	return -1;
}
// Вспомогательная функция (вставь её прямо над SolveTwoBoneIK)
static float SoftClamp(float v, float lo, float hi, float zone)
{
	if (v > hi - zone) {
		float t = (v - (hi - zone)) / zone;
		return (hi - zone) + zone * (1.0f - expf(-t));
	}
	if (v < lo + zone) {
		float t = ((lo + zone) - v) / zone;
		return (lo + zone) - zone * (1.0f - expf(-t));
	}
	return v;
}

//void Game3::SolveTwoBoneIK(const SkinnedModel& m, std::vector<LocalPose>& pose, const IKChain& ik)
//{
//	using namespace DirectX;
//	if (ik.weight <= 0.0f || ik.root < 0 || ik.mid < 0 || ik.end < 0) return;
//
//	const size_t nb = m.bones.size();
//
//	// 1. Глобальные матрицы
//	std::vector<XMMATRIX> G(nb);
//	for (size_t i = 0; i < nb; ++i)
//	{
//		XMMATRIX L = XMMatrixScalingFromVector(XMLoadFloat3(&pose[i].s))
//			* XMMatrixRotationQuaternion(XMQuaternionNormalize(XMLoadFloat4(&pose[i].r)))
//			* XMMatrixTranslationFromVector(XMLoadFloat3(&pose[i].t));
//		G[i] = (m.bones[i].parent >= 0) ? L * G[m.bones[i].parent] : L;
//	}
//
//	XMVECTOR A = G[ik.root].r[3];
//	XMVECTOR B = G[ik.mid].r[3];
//	XMVECTOR C = G[ik.end].r[3];
//	XMVECTOR T = XMLoadFloat3(&ik.target);
//
//	float lenAB = XMVectorGetX(XMVector3Length(B - A));
//	float lenBC = XMVectorGetX(XMVector3Length(C - B));
//	XMVECTOR AT = T - A;
//	float dist = XMVectorGetX(XMVector3Length(AT));
//	if (dist < 1e-5f || lenAB < 1e-5f || lenBC < 1e-5f) return;
//
//	float d = (std::min)(dist, (lenAB + lenBC) * 0.999f);
//	d = (std::max)(d, fabsf(lenAB - lenBC) + 1e-4f);
//
//	// 2. Считаем угол
//	float cosKnee = (lenAB * lenAB + lenBC * lenBC - d * d) / (2.0f * lenAB * lenBC);
//	cosKnee = std::clamp(cosKnee, -1.0f, 1.0f);
//	float kneeAngle = acosf(cosKnee);
//
//	// =========================================================
//	// === МЯГКИЕ ЛИМИТЫ (SOFT CLAMP) ===========================
//	// =========================================================
//	// Используем лимиты из нашей структуры IKChain!
//	kneeAngle = SoftClamp(kneeAngle, ik.limits.minBend, ik.limits.maxBend, ik.limits.softZone);
//
//	// Пересчитываем дистанцию
//	d = sqrtf(lenAB * lenAB + lenBC * lenBC - 2.0f * lenAB * lenBC * cosf(kneeAngle));
//	// =========================================================
//
//	// 3. Угол при бедре
//	float cosA = (lenAB * lenAB + d * d - lenBC * lenBC) / (2.0f * lenAB * d);
//	cosA = std::clamp(cosA, -1.0f, 1.0f);
//	float angA = acosf(cosA);
//
//	// 4. Pole Vector
//	XMVECTOR dir = XMVector3Normalize(AT);
//	XMVECTOR poleDir = XMLoadFloat3(&ik.pole);
//	poleDir = poleDir - dir * XMVector3Dot(poleDir, dir);
//	if (XMVectorGetX(XMVector3LengthSq(poleDir)) < 1e-8f) return;
//	poleDir = XMVector3Normalize(poleDir);
//
//	XMVECTOR newB = A + (dir * cosf(angA) + poleDir * sinf(angA)) * lenAB;
//
//	// 5. Доворот костей
//	auto aimBone = [&](int bone, int child, XMVECTOR newChildPos, bool isRootBone)
//		{
//			XMVECTOR P = G[bone].r[3];
//			XMVECTOR oldDir = XMVector3Normalize(G[child].r[3] - P);
//			XMVECTOR newDir = XMVector3Normalize(newChildPos - P);
//
//			float dotv = std::clamp(XMVectorGetX(XMVector3Dot(oldDir, newDir)), -1.0f, 1.0f);
//			if (dotv > 0.99999f) return;
//
//			XMVECTOR axis = XMVector3Cross(oldDir, newDir);
//			if (XMVectorGetX(XMVector3LengthSq(axis)) < 1e-10f) return;
//			axis = XMVector3Normalize(axis);
//
//			float angle = acosf(dotv);
//			XMVECTOR dq = XMQuaternionRotationAxis(axis, angle);
//
//			// =========================================================
//			// === ЛИМИТЫ ДЛЯ ШАРОВОГО СУСТАВА (КОНУС) =================
//			// =========================================================
//			if (isRootBone) {
//				// 1. Ограничиваем Swing (угол отклонения бедра)
//				if (angle > ik.limits.coneAngle) {
//					angle = ik.limits.coneAngle;
//					dq = XMQuaternionRotationAxis(axis, angle); // Обрезали конус
//				}
//			}
//
//			// Извлекаем ПОВОРОТ РОДИТЕЛЯ
//			int par = m.bones[bone].parent;
//			XMVECTOR parentRot = XMQuaternionIdentity();
//			if (par >= 0)
//			{
//				XMVECTOR pS, pR, pT;
//				XMMatrixDecompose(&pS, &pR, &pT, G[par]);
//				parentRot = pR;
//			}
//
//			// Переводим в локальное пространство
//			XMVECTOR localDq = XMQuaternionMultiply(XMQuaternionMultiply(parentRot, dq), XMQuaternionInverse(parentRot));
//
//			// =========================================================
//			// === ЛИМИТЫ ДЛЯ TWIST (СКРУЧИВАНИЕ) ======================
//			// =========================================================
//			if (isRootBone) {
//				// Ось кости в локальном пространстве (направление на ребенка)
//				XMVECTOR boneAxis = XMVector3Normalize(XMLoadFloat3(&pose[child].t));
//
//				XMVECTOR swing, twist;
//				SwingTwist(localDq, boneAxis, swing, twist);
//
//				// Считаем угол текущего twist
//				float twAngle = 2.0f * atan2f(XMVectorGetX(XMVector3Dot(XMVectorSet(XMVectorGetX(twist), XMVectorGetY(twist), XMVectorGetZ(twist), 0), boneAxis)), XMVectorGetW(twist));
//
//				// Ограничиваем угол
//				float clampedTwAngle = std::clamp(twAngle, ik.limits.twistMin, ik.limits.twistMax);
//
//				// Пересобираем twist
//				XMVECTOR newTwist = XMQuaternionRotationAxis(boneAxis, clampedTwAngle);
//
//				// Пересобираем итоговую дельту
//				localDq = XMQuaternionMultiply(swing, newTwist);
//			}
//			// =========================================================
//
//			XMVECTOR cur = XMLoadFloat4(&pose[bone].r);
//			XMVECTOR res = XMQuaternionNormalize(XMQuaternionMultiply(cur, localDq));
//
//			XMVECTOR blended = XMQuaternionSlerp(cur, res, ik.weight);
//			XMStoreFloat4(&pose[bone].r, blended);
//		};
//
//
//	aimBone(ik.root, ik.mid, newB, true); // true = включить конус и twist
//
//	// Пересчёт глобальных после правки корня
//	for (size_t i = (size_t)ik.root; i < nb; ++i)
//	{
//		XMMATRIX L = XMMatrixScalingFromVector(XMLoadFloat3(&pose[i].s))
//			* XMMatrixRotationQuaternion(XMQuaternionNormalize(XMLoadFloat4(&pose[i].r)))
//			* XMMatrixTranslationFromVector(XMLoadFloat3(&pose[i].t));
//		G[i] = (m.bones[i].parent >= 0) ? L * G[m.bones[i].parent] : L;
//	}
//
//	// Для колена isRootBone = false (лимиты колена мы уже посчитали выше через SoftClamp)
//	aimBone(ik.mid, ik.end, T, false);
//}

static bool CompileHlsl(const std::wstring& file, const char* entry, const char* target, Microsoft::WRL::ComPtr<ID3DBlob>& out)
{
	Microsoft::WRL::ComPtr<ID3DBlob> err;
	HRESULT hr = D3DCompileFromFile(file.c_str(), nullptr, nullptr, entry, target,
		D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION, 0, &out, &err);
	if (FAILED(hr))
	{
		if (err) OutputDebugStringA((char*)err->GetBufferPointer());
		return false;
	}
	return true;
}

bool Game3::ReloadShaders()
{
	using Microsoft::WRL::ComPtr;
	const std::wstring f = GetAssettsFullPath(L"shaders3d.hlsl");
	ComPtr<ID3DBlob> vs, ps, svs, sps, skvs;
	if (!CompileHlsl(f, "VSMain", "vs_5_0", vs) || !CompileHlsl(f, "PSMain", "ps_5_0", ps) ||
		!CompileHlsl(f, "VSSky", "vs_5_0", svs) || !CompileHlsl(f, "PSSky", "ps_5_0", sps) ||
		!CompileHlsl(f, "VSSkin", "vs_5_0", skvs))
	{
		OutputDebugStringA("Reload: ошибка компиляции, старые шейдеры оставлены\n");
		return false;
	}

	WaitforPreviousFrame();

	D3D12_INPUT_ELEMENT_DESC layout[] =
	{
		{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,   0, 0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
		{"COLOR",   0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,12,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
		{"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,      0,28,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
		{"NORMAL",  0,DXGI_FORMAT_R32G32B32_FLOAT,   0,36,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
		{"TANGENT", 0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,48,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
	};
	D3D12_INPUT_ELEMENT_DESC skinLayout[] =
	{
		{"POSITION",    0, DXGI_FORMAT_R32G32B32_FLOAT,    0,  0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
		{"NORMAL",      0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
		{"TEXCOORD",    0, DXGI_FORMAT_R32G32_FLOAT,       0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
		{"BLENDINDICES",0, DXGI_FORMAT_R16G16B16A16_UINT,  0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
		{"BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 40, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
	};

	D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
	d.InputLayout = { layout, _countof(layout) };
	d.pRootSignature = m_rootSignature.Get();
	d.VS = CD3DX12_SHADER_BYTECODE(vs.Get());
	d.PS = CD3DX12_SHADER_BYTECODE(ps.Get());
	d.RasterizerState = CD3DX12_RASTERIZER_DESC(D3D12_DEFAULT);
	d.BlendState = CD3DX12_BLEND_DESC(D3D12_DEFAULT);
	d.DepthStencilState.DepthEnable = TRUE;
	d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
	d.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
	d.SampleMask = UINT_MAX;
	d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
	d.NumRenderTargets = 1;
	d.RTVFormats[0] = HdrFormat;
	d.SampleDesc.Count = MsaaSamples;
	d.DSVFormat = DXGI_FORMAT_D32_FLOAT;

	ComPtr<ID3D12PipelineState> nMain, nSky, nSkin;
	if (FAILED(my_device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&nMain)))) return false;

	auto sk = d;
	sk.InputLayout = { skinLayout, _countof(skinLayout) };
	sk.VS = CD3DX12_SHADER_BYTECODE(skvs.Get());
	if (FAILED(my_device->CreateGraphicsPipelineState(&sk, IID_PPV_ARGS(&nSkin)))) return false;

	auto sd = d;
	sd.InputLayout = { nullptr, 0 };
	sd.VS = CD3DX12_SHADER_BYTECODE(svs.Get());
	sd.PS = CD3DX12_SHADER_BYTECODE(sps.Get());
	sd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
	sd.DepthStencilState.DepthEnable = FALSE;
	sd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
	if (FAILED(my_device->CreateGraphicsPipelineState(&sd, IID_PPV_ARGS(&nSky)))) return false;

	m_pipelineState = nMain; m_pipelineStateSky = nSky; m_psoSkin = nSkin;
	OutputDebugStringA("Reload: шейдеры перезагружены\n");
	return true;
}

void Game3::SolveTwoBoneIK(const SkinnedModel& m, std::vector<LocalPose>& pose,
	const IKChain& ik, std::vector<DirectX::XMMATRIX>& G)
{
	using namespace DirectX;
	if (ik.weight <= 0.0f || ik.root < 0 || ik.mid < 0 || ik.end < 0) return;

	XMVECTOR A = G[ik.root].r[3];
	XMVECTOR B = G[ik.mid].r[3];
	XMVECTOR C = G[ik.end].r[3];
	XMVECTOR T = XMLoadFloat3(&ik.target);

	float lenAB = XMVectorGetX(XMVector3Length(B - A));
	float lenBC = XMVectorGetX(XMVector3Length(C - B));
	XMVECTOR AT = T - A;
	float dist = XMVectorGetX(XMVector3Length(AT));
	if (dist < 1e-5f || lenAB < 1e-5f || lenBC < 1e-5f) return;

	float d = (std::min)(dist, (lenAB + lenBC) * 0.999f);
	d = (std::max)(d, fabsf(lenAB - lenBC) + 1e-4f);

	float cosKnee = (lenAB * lenAB + lenBC * lenBC - d * d) / (2.0f * lenAB * lenBC);
	cosKnee = std::clamp(cosKnee, -1.0f, 1.0f);
	float kneeAngle = acosf(cosKnee);
	kneeAngle = SoftClamp(kneeAngle, ik.limits.minBend, ik.limits.maxBend, ik.limits.softZone);
	d = sqrtf(lenAB * lenAB + lenBC * lenBC - 2.0f * lenAB * lenBC * cosf(kneeAngle));

	float cosA = (lenAB * lenAB + d * d - lenBC * lenBC) / (2.0f * lenAB * d);
	cosA = std::clamp(cosA, -1.0f, 1.0f);
	float angA = acosf(cosA);

	XMVECTOR dir = XMVector3Normalize(AT);
	XMVECTOR poleDir = XMLoadFloat3(&ik.pole);
	poleDir = poleDir - dir * XMVector3Dot(poleDir, dir);
	if (XMVectorGetX(XMVector3LengthSq(poleDir)) < 1e-8f) return;
	poleDir = XMVector3Normalize(poleDir);

	XMVECTOR newB = A + (dir * cosf(angA) + poleDir * sinf(angA)) * lenAB;

	// Быстрый пересчёт одной кости (без полного ComputeGlobals)
	auto rebuildBone = [&](int idx) {
		if (idx < 0 || idx >= (int)m.bones.size()) return;
		XMMATRIX L = XMMatrixScalingFromVector(XMLoadFloat3(&pose[idx].s))
			* XMMatrixRotationQuaternion(XMQuaternionNormalize(XMLoadFloat4(&pose[idx].r)))
			* XMMatrixTranslationFromVector(XMLoadFloat3(&pose[idx].t));
		int p = m.bones[idx].parent;
		G[idx] = (p >= 0) ? L * G[p] : L;
		};

	auto aimBone = [&](int bone, int child, XMVECTOR newChildPos, bool isRootBone)
		{
			XMVECTOR P = G[bone].r[3];
			XMVECTOR oldDir = XMVector3Normalize(G[child].r[3] - P);
			XMVECTOR newDir = XMVector3Normalize(newChildPos - P);

			float dotv = std::clamp(XMVectorGetX(XMVector3Dot(oldDir, newDir)), -1.0f, 1.0f);
			if (dotv > 0.99999f) return;

			XMVECTOR axis = XMVector3Cross(oldDir, newDir);
			if (XMVectorGetX(XMVector3LengthSq(axis)) < 1e-10f) return;
			axis = XMVector3Normalize(axis);

			float angle = acosf(dotv);
			XMVECTOR dq = XMQuaternionRotationAxis(axis, angle);

			if (isRootBone && angle > ik.limits.coneAngle) {
				angle = ik.limits.coneAngle;
				dq = XMQuaternionRotationAxis(axis, angle);
			}

			int par = m.bones[bone].parent;
			DirectX::XMVECTOR parentRot = DirectX::XMQuaternionIdentity();
			if (par >= 0) {
				DirectX::XMVECTOR pS, pR, pT;
				DirectX::XMMatrixDecompose(&pS, &pR, &pT, G[par]);
				parentRot = pR;
			}

			XMVECTOR localDq = XMQuaternionMultiply(
				XMQuaternionMultiply(parentRot, dq), XMQuaternionInverse(parentRot));

			if (isRootBone) {
				XMVECTOR boneAxis = XMVector3Normalize(XMLoadFloat3(&pose[child].t));
				XMVECTOR swing, twist;
				SwingTwist(localDq, boneAxis, swing, twist);

				float twAngle = 2.0f * atan2f(
					XMVectorGetX(XMVector3Dot(
						XMVectorSet(XMVectorGetX(twist), XMVectorGetY(twist),
							XMVectorGetZ(twist), 0), boneAxis)),
					XMVectorGetW(twist));

				float clampedTw = std::clamp(twAngle, ik.limits.twistMin, ik.limits.twistMax);
				XMVECTOR newTwist = XMQuaternionRotationAxis(boneAxis, clampedTw);
				localDq = XMQuaternionMultiply(swing, newTwist);
			}

			XMVECTOR cur = XMLoadFloat4(&pose[bone].r);
			XMVECTOR res = XMQuaternionNormalize(XMQuaternionMultiply(cur, localDq));
			XMVECTOR blended = XMQuaternionSlerp(cur, res, ik.weight);
			XMStoreFloat4(&pose[bone].r, blended);
		};

	// Поворот root → пересчёт только chain-костей
	aimBone(ik.root, ik.mid, newB, true);
	rebuildBone(ik.root);
	rebuildBone(ik.mid);
	rebuildBone(ik.end);

	// Поворот mid → пересчёт mid и end
	aimBone(ik.mid, ik.end, T, false);
	rebuildBone(ik.mid);
	rebuildBone(ik.end);
}

void Game3::ApplyFootIK(std::vector<LocalPose>& pose, const DirectX::XMMATRIX& objModel,
	std::vector<DirectX::XMMATRIX>& G, float dt)
{
	if (m_hips < 0) return;

	DirectX::XMMATRIX inv = DirectX::XMMatrixInverse(nullptr, objModel);
	ComputeGlobals(m_skinModel, pose, G);

	// Все 3 chain'а. Берём только те, у которых кости найдены.
	IKChain* allLegs[3] = { &m_ikLegL, &m_ikLegR, &m_ikLegFront };
	IKChain* legs[3];
	int nLegs = 0;
	for (int k = 0; k < 3; ++k) {
		if (allLegs[k]->root >= 0 && allLegs[k]->mid >= 0 && allLegs[k]->end >= 0)
			legs[nLegs++] = allLegs[k];
	}
	if (nLegs == 0) return;

	// 1. Стопы в мире + смещение до земли
	DirectX::XMVECTOR footW[3]; float off[3];
	for (int k = 0; k < nLegs; ++k)
	{
		footW[k] = DirectX::XMVector3TransformCoord(G[legs[k]->end].r[3], objModel);
		float gy = GroundHeight(DirectX::XMVectorGetX(footW[k]), DirectX::XMVectorGetZ(footW[k]));
		off[k] = (gy + m_footHeight) - DirectX::XMVectorGetY(footW[k]);
	}

	// 2. Pelvis drop — только вниз, по минимуму из ВСЕХ лап
	float drop = 0.0f;
	for (int k = 0; k < nLegs; ++k)
		drop = (std::min)(drop, off[k]);
	m_pelvisDropSmooth += (drop - m_pelvisDropSmooth) * (std::min)(1.0f, 10.0f * dt);

	DirectX::XMVECTOR dropModel = DirectX::XMVector3TransformNormal(
		DirectX::XMVectorSet(0, m_pelvisDropSmooth, 0, 0), inv);
	DirectX::XMVECTOR t = DirectX::XMVectorAdd(
		DirectX::XMLoadFloat3(&pose[m_hips].t), dropModel);
	DirectX::XMStoreFloat3(&pose[m_hips].t, t);

	ComputeGlobals(m_skinModel, pose, G);

	// 3. Foot IK по каждой ноге — параллельно (безопасно, если кости не пересекаются)
	auto processLeg = [&](int k)
		{
			DirectX::XMVECTOR footNow = DirectX::XMVector3TransformCoord(G[legs[k]->end].r[3], objModel);
			float gy = GroundHeight(DirectX::XMVectorGetX(footNow), DirectX::XMVectorGetZ(footNow)) + m_footHeight;
			DirectX::XMVECTOR targetW = DirectX::XMVectorSetY(footNow, gy);

			// Фикс от шара: если цель выше бёдер — выключаем IK
			DirectX::XMVECTOR hipW = DirectX::XMVector3TransformCoord(G[legs[k]->root].r[3], objModel);
			if (DirectX::XMVectorGetY(targetW) > DirectX::XMVectorGetY(hipW) - 0.05f)
			{
				legs[k]->weight = 0.0f;
				DirectX::XMStoreFloat3(&legs[k]->target, G[legs[k]->end].r[3]);
				return;
			}

			float lift = DirectX::XMVectorGetY(footNow) - gy;
			float w = std::clamp(1.0f - lift / 0.15f, 0.0f, 1.0f);

			IKChain ik = *legs[k];
			DirectX::XMStoreFloat3(&ik.target, DirectX::XMVector3TransformCoord(targetW, inv));

			DirectX::XMVECTOR A = G[ik.root].r[3], B = G[ik.mid].r[3], C = G[ik.end].r[3];
			DirectX::XMVECTOR mid = DirectX::XMVectorScale(DirectX::XMVectorAdd(A, C), 0.5f);
			DirectX::XMVECTOR poleVec = DirectX::XMVectorSubtract(B, mid);
			DirectX::XMStoreFloat3(&ik.pole, poleVec);
			ik.weight = w;

			SolveTwoBoneIK(m_skinModel, pose, ik, G);

			legs[k]->target = ik.target;
			legs[k]->weight = w;
		};

	if (m_pool && nLegs >= 3)
	{
		m_pool->ParallelFor((uint32_t)nLegs, 1, [&](uint32_t b, uint32_t e) {
			for (uint32_t i = b; i < e; ++i)
				processLeg((int)i);
			});
	}
	else
	{
		for (int k = 0; k < nLegs; ++k)
			processLeg(k);
	}
}

int Game3::AddFox(DirectX::XMFLOAT3 pos, float scale)
{
	using namespace DirectX;

	FoxInstance fox;

	// 1. Спавн объекта в сцене
	auto& obj = AddObject(100, pos, scale);
	fox.sceneObj = (int)m_objects.size() - 1;
	obj.mat.textureId = m_foxTextureId;  // выставишь позже, если нужна текстура

	// 2. Instance slot (bone buffer общий, per-instance offset)
	fox.instanceIndex = (UINT)m_foxes.size();
	fox.boneOffset = fox.instanceIndex * MaxBones;

	if (fox.instanceIndex >= MaxFoxInstances) {
		OutputDebugStringA("ERROR: too many foxes! Increase MaxFoxInstances\n");
		return -1;
	}

	// 3. IK chains (индексы одинаковые для всех — модель общая)
	fox.hips = FindBone(m_skinModel, "Hip");

	fox.ikLegL = {};
	fox.ikLegL.root = FindBone(m_skinModel, "LeftLeg01");
	fox.ikLegL.mid = FindBone(m_skinModel, "LeftLeg02");
	fox.ikLegL.end = FindBone(m_skinModel, "LeftFoot01");
	fox.ikLegL.pole = { 0.0f, 0.0f, -1.0f };
	fox.ikLegL.limits.minBend = XMConvertToRadians(40.0f);
	fox.ikLegL.limits.maxBend = XMConvertToRadians(155.0f);
	fox.ikLegL.limits.softZone = XMConvertToRadians(10.0f);
	fox.ikLegL.limits.coneAngle = XMConvertToRadians(70.0f);
	fox.ikLegL.limits.twistMin = XMConvertToRadians(-10.0f);
	fox.ikLegL.limits.twistMax = XMConvertToRadians(10.0f);

	fox.ikLegR = {};
	fox.ikLegR.root = FindBone(m_skinModel, "RightLeg01");
	fox.ikLegR.mid = FindBone(m_skinModel, "RightLeg02");
	fox.ikLegR.end = FindBone(m_skinModel, "RightFoot01");
	fox.ikLegR.pole = { 0.0f, 0.0f, -1.0f };
	fox.ikLegR.limits.minBend = XMConvertToRadians(40.0f);
	fox.ikLegR.limits.maxBend = XMConvertToRadians(155.0f);
	fox.ikLegR.limits.softZone = XMConvertToRadians(10.0f);
	fox.ikLegR.limits.coneAngle = XMConvertToRadians(70.0f);
	fox.ikLegR.limits.twistMin = XMConvertToRadians(-10.0f);
	fox.ikLegR.limits.twistMax = XMConvertToRadians(10.0f);

	fox.ikLegFront = {};
	fox.ikLegFront.root = 10;
	fox.ikLegFront.mid = 11;
	fox.ikLegFront.end = 12;
	fox.ikLegFront.pole = { 0.0f, 0.0f, 1.0f };
	fox.ikLegFront.limits.minBend = XMConvertToRadians(20.0f);
	fox.ikLegFront.limits.maxBend = XMConvertToRadians(160.0f);
	fox.ikLegFront.limits.softZone = XMConvertToRadians(10.0f);
	fox.ikLegFront.limits.coneAngle = XMConvertToRadians(60.0f);
	fox.ikLegFront.limits.twistMin = XMConvertToRadians(-15.0f);
	fox.ikLegFront.limits.twistMax = XMConvertToRadians(15.0f);

	// 4. Резерв под per-frame temp (128 костей)
	const size_t nb = m_skinModel.bones.size();
	fox.pose.resize(nb);
	fox.pa.resize(nb);
	fox.pb.resize(nb);
	fox.G.resize(nb);

	fox.footHeight = 0.05f;   // подбери под модель

	// 5. Стартовый клип (idle или первый)
	fox.clipCur = 0;
	fox.timeCur = 0;
	fox.fade = 1.0f;

	m_foxes.push_back(std::move(fox));

	std::cout << "Added fox #" << (m_foxes.size() - 1)
		<< " at (" << pos.x << ", " << pos.y << ", " << pos.z << ")\n";

	return (int)m_foxes.size() - 1;
}

void Game3::UpdateFox(FoxInstance& fox, const DirectX::XMMATRIX& model, float dt, bool moving, bool run)
{
	if (m_skinModel.clips.empty()) return;

	// =========================================================
	// === CPU LOD: ЗАМОРАЖИВАЕМ ДАЛЕКИХ ЛИС ===================
	// =========================================================
	const SceneObject& obj = m_objects[fox.sceneObj];
	DirectX::XMVECTOR camPosV = DirectX::XMLoadFloat3(&m_cam.position);
	DirectX::XMVECTOR foxPosV = DirectX::XMLoadFloat3(&obj.pos);
	DirectX::XMVECTOR diff = DirectX::XMVectorSubtract(foxPosV, camPosV); // <-- Используем функцию
	float distToCam = DirectX::XMVectorGetX(DirectX::XMVector3Length(diff));

	// Если лиса дальше 25 метров, выходим. 
	// В буфере m_allFoxBonesMapped останутся матрицы с прошлого кадра.
	if (distToCam > 25.0f) {
		return;
	}
	// =========================================================

	const int nc = (int)m_skinModel.clips.size();

	// ★ ВЫБОР КЛИПА по вводу
	int want = 0;                    // 0 = idle / Survey
	if (moving) want = 1;            // 1 = Walk
	if (moving && run) want = 2;     // 2 = Run
	want = (std::min)(want, nc - 1);   // защита от выхода за пределы

	// ★ ПЕРЕХОД на новый клип (если сменился)
	if (want != fox.clipCur) {
		fox.clipPrev = fox.clipCur;
		fox.timePrev = fox.timeCur;
		fox.clipCur = want;
		fox.timeCur = 0;
		fox.fade = 0.0f;         // сброс fade → blending с предыдущим
	}

	fox.clipCur = (std::min)(fox.clipCur, nc - 1);
	fox.clipPrev = (std::min)(fox.clipPrev, nc - 1);

	const bool advance = (nc > 1) || moving;
	if (advance) { fox.timeCur += dt; fox.timePrev += dt; }
	fox.fade = (std::min)(1.0f, fox.fade + dt / FadeTime);

	// Сэмпл клипов
	SampleClip(m_skinModel, &m_skinModel.clips[fox.clipCur], fox.timeCur, fox.pa);
	if (fox.fade < 1.0f) {
		SampleClip(m_skinModel, &m_skinModel.clips[fox.clipPrev], fox.timePrev, fox.pb);
		BlendPoses(fox.pb, fox.pa, fox.fade, fox.pose);
	}
	else fox.pose = fox.pa;

	// Автоматический foot IK
	ApplyFootIK(fox, model, dt);

	// AlignFootToNormal — стопы по нормали
	DirectX::XMMATRIX invModel = DirectX::XMMatrixInverse(nullptr, model);
	DirectX::XMVECTOR worldNormal = DirectX::XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
	DirectX::XMVECTOR modelNormal = DirectX::XMVector3Normalize(
		DirectX::XMVector3TransformNormal(worldNormal, invModel));

	IKChain* legs[3] = { &fox.ikLegL, &fox.ikLegR, &fox.ikLegFront };
	for (int k = 0; k < 3; ++k) {
		IKChain& c = *legs[k];
		if (c.weight < 0.01f || c.end < 0) continue;

		DirectX::XMVECTOR footRot = DirectX::XMQuaternionRotationMatrix(fox.G[c.end]);
		DirectX::XMVECTOR footUpModel = DirectX::XMVector3Normalize(
			DirectX::XMVector3Rotate(DirectX::XMVectorSet(0, 1, 0, 0), footRot));

		DirectX::XMVECTOR axis = DirectX::XMVector3Cross(footUpModel, modelNormal);
		float dotv = std::clamp(DirectX::XMVectorGetX(
			DirectX::XMVector3Dot(footUpModel, modelNormal)), -1.0f, 1.0f);
		float angle = acosf(dotv);

		if (angle < 0.01f || DirectX::XMVectorGetX(DirectX::XMVector3LengthSq(axis)) < 1e-8f) continue;
		axis = DirectX::XMVector3Normalize(axis);

		DirectX::XMVECTOR dq = DirectX::XMQuaternionRotationAxis(axis, angle);

		int par = m_skinModel.bones[c.end].parent;
		DirectX::XMVECTOR parentRot = DirectX::XMQuaternionIdentity();
		if (par >= 0) {
			DirectX::XMVECTOR pS, pR, pT;
			DirectX::XMMatrixDecompose(&pS, &pR, &pT, fox.G[par]);
			parentRot = pR;
		}

		DirectX::XMVECTOR localDq = DirectX::XMQuaternionMultiply(
			DirectX::XMQuaternionMultiply(parentRot, dq),
			DirectX::XMQuaternionInverse(parentRot));

		DirectX::XMVECTOR cur = DirectX::XMLoadFloat4(&fox.pose[c.end].r);
		DirectX::XMVECTOR res = DirectX::XMQuaternionNormalize(
			DirectX::XMQuaternionMultiply(cur, localDq));
		float smooth = 1.0f - expf(-15.0f * (std::min)(dt, 0.05f));
		DirectX::XMStoreFloat4(&fox.pose[c.end].r,
			DirectX::XMQuaternionSlerp(cur, res, c.weight * smooth));
	}

	// Pitch/Roll — наклон корпуса
	if (fox.hips >= 0)
	{
		float hRear = (fox.ikLegL.target.y + fox.ikLegR.target.y) * 0.5f;
		float hFront = fox.ikLegFront.target.y;
		float hLeft = fox.ikLegL.target.y;
		float hRight = fox.ikLegR.target.y;

		float pitchAngle = atan2f(hFront - hRear, 20.0f) * 0.5f;
		float rollAngle = atan2f(hRight - hLeft, 10.0f) * 0.5f;

		DirectX::XMVECTOR qPitch = DirectX::XMQuaternionRotationAxis(DirectX::XMVectorSet(1, 0, 0, 0), pitchAngle);
		DirectX::XMVECTOR qRoll = DirectX::XMQuaternionRotationAxis(DirectX::XMVectorSet(0, 0, 1, 0), rollAngle);
		DirectX::XMVECTOR qTilt = DirectX::XMQuaternionMultiply(qPitch, qRoll);

		DirectX::XMVECTOR currentHipRot = DirectX::XMLoadFloat4(&fox.pose[fox.hips].r);
		float alpha = 1.0f - expf(-10.0f * (std::min)(dt, 0.05f));
		DirectX::XMVECTOR targetHipRot = DirectX::XMQuaternionMultiply(qTilt, currentHipRot);
		DirectX::XMVECTOR finalHipRot = DirectX::XMQuaternionSlerp(currentHipRot, targetHipRot, alpha);
		DirectX::XMStoreFloat4(&fox.pose[fox.hips].r, DirectX::XMQuaternionNormalize(finalHipRot));
	}

	// Пересчёт G после наклона корпуса — для PoseToSkin
	ComputeGlobals(m_skinModel, fox.pose, fox.G);

	// PoseToSkin + запись в GPU buffer этого fox
	std::vector<DirectX::XMFLOAT4X4> skin;
	PoseToSkin(m_skinModel, fox.pose, skin);
	DirectX::XMFLOAT4X4* dstBones = m_allFoxBonesMapped + fox.boneOffset;
	for (size_t i = 0; i < skin.size() && i < MaxBones; ++i)
		DirectX::XMStoreFloat4x4(&dstBones[i],
			DirectX::XMMatrixTranspose(DirectX::XMLoadFloat4x4(&skin[i])));
}


void Game3::ApplyFootIK(FoxInstance& fox, const DirectX::XMMATRIX& objModel, float dt)
{
	if (fox.hips < 0) return;

	DirectX::XMMATRIX inv = DirectX::XMMatrixInverse(nullptr, objModel);
	ComputeGlobals(m_skinModel, fox.pose, fox.G);

	// Активные chain'ы
	IKChain* allLegs[3] = { &fox.ikLegL, &fox.ikLegR, &fox.ikLegFront };
	IKChain* legs[3];
	int nLegs = 0;
	for (int k = 0; k < 3; ++k) {
		if (allLegs[k]->root >= 0 && allLegs[k]->mid >= 0 && allLegs[k]->end >= 0)
			legs[nLegs++] = allLegs[k];
	}
	if (nLegs == 0) return;

	// Стопы в мире + смещение до земли
	DirectX::XMVECTOR footW[3]; float off[3];
	for (int k = 0; k < nLegs; ++k) {
		footW[k] = DirectX::XMVector3TransformCoord(fox.G[legs[k]->end].r[3], objModel);
		float gy = GroundHeight(
			DirectX::XMVectorGetX(footW[k]),
			DirectX::XMVectorGetZ(footW[k]));
		off[k] = (gy + fox.footHeight) - DirectX::XMVectorGetY(footW[k]);
	}

	// Pelvis drop
	float drop = 0.0f;
	for (int k = 0; k < nLegs; ++k)
		drop = (std::min)(drop, off[k]);
	fox.pelvisDropSmooth += (drop - fox.pelvisDropSmooth) * (std::min)(1.0f, 10.0f * dt);

	DirectX::XMVECTOR dropModel = DirectX::XMVector3TransformNormal(
		DirectX::XMVectorSet(0, fox.pelvisDropSmooth, 0, 0), inv);
	DirectX::XMVECTOR t = DirectX::XMVectorAdd(
		DirectX::XMLoadFloat3(&fox.pose[fox.hips].t), dropModel);
	DirectX::XMStoreFloat3(&fox.pose[fox.hips].t, t);

	ComputeGlobals(m_skinModel, fox.pose, fox.G);

	// Foot IK по каждой ноге
	for (int k = 0; k < nLegs; ++k)
	{
		DirectX::XMVECTOR footNow = DirectX::XMVector3TransformCoord(
			fox.G[legs[k]->end].r[3], objModel);
		float gy = GroundHeight(
			DirectX::XMVectorGetX(footNow),
			DirectX::XMVectorGetZ(footNow)) + fox.footHeight;
		DirectX::XMVECTOR targetW = DirectX::XMVectorSetY(footNow, gy);

		// Фикс от шара: если цель выше бёдер — выключаем IK
	// не даём цели подняться выше бедра — вместо выключения IK
		DirectX::XMVECTOR hipW = DirectX::XMVector3TransformCoord(
			fox.G[legs[k]->root].r[3], objModel);
		float maxY = DirectX::XMVectorGetY(hipW) - 0.05f;
		if (gy > maxY) {
			gy = maxY;
			targetW = DirectX::XMVectorSetY(footNow, gy);
		}

		float lift = DirectX::XMVectorGetY(footNow) - gy;
		float w = std::clamp(1.0f - lift / 0.15f, 0.0f, 1.0f);

		IKChain ik = *legs[k];
		DirectX::XMStoreFloat3(&ik.target,
			DirectX::XMVector3TransformCoord(targetW, inv));

		DirectX::XMVECTOR A = fox.G[ik.root].r[3];
		DirectX::XMVECTOR B = fox.G[ik.mid].r[3];
		DirectX::XMVECTOR C = fox.G[ik.end].r[3];
		DirectX::XMVECTOR mid = DirectX::XMVectorScale(
			DirectX::XMVectorAdd(A, C), 0.5f);
		DirectX::XMVECTOR poleVec = DirectX::XMVectorSubtract(B, mid);
		DirectX::XMStoreFloat3(&ik.pole, poleVec);
		ik.weight = w;

		SolveTwoBoneIK(m_skinModel, fox.pose, ik, fox.G);

		legs[k]->target = ik.target;
		legs[k]->weight = w;
	}
}

UINT Game3::LoadTextureFileAsync(const std::wstring& path)
{
	using Microsoft::WRL::ComPtr;

	const UINT k = m_textureCount++;
	if (k >= MaxTextures) throw std::runtime_error("too many textures");

	// ─── 1. Placeholder: 1×1 белый для BaseColor (слот 4k) ───
	{
		uint8_t white[4] = { 255, 255, 255, 255 };
		ComPtr<ID3D12Resource> tex, upload;
		CreateTextureWithMips(white, 1, 1, tex, upload);

		D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
		srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
		srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		srv.Texture2D.MipLevels = (UINT)-1;
		CD3DX12_CPU_DESCRIPTOR_HANDLE slot(
			m_srvHeap->GetCPUDescriptorHandleForHeapStart(), 4 * k, m_srvInc);
		my_device->CreateShaderResourceView(tex.Get(), &srv, slot);

		m_textures.push_back(tex);
		m_asyncUploadKeep.push_back(upload);
	}

	// ─── 2. Placeholder: плоская нормаль (слот 4k+2) ───
	{
		uint8_t flat[16] = { 128, 128, 255, 255,  128, 128, 255, 255,
							 128, 128, 255, 255,  128, 128, 255, 255 };
		ComPtr<ID3D12Resource> tex, upload;
		CreateTextureWithMips(flat, 2, 2, tex, upload);

		D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
		srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		srv.Texture2D.MipLevels = (UINT)-1;
		CD3DX12_CPU_DESCRIPTOR_HANDLE slot(
			m_srvHeap->GetCPUDescriptorHandleForHeapStart(), 4 * k + 2, m_srvInc);
		my_device->CreateShaderResourceView(tex.Get(), &srv, slot);

		m_textures.push_back(tex);
		m_asyncUploadKeep.push_back(upload);
	}

	// ─── 3. Placeholder: белый MR (слот 4k+3) ───
	{
		uint8_t white[16]; memset(white, 255, 16);
		ComPtr<ID3D12Resource> tex, upload;
		CreateTextureWithMips(white, 2, 2, tex, upload);

		D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
		srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		srv.Texture2D.MipLevels = (UINT)-1;
		CD3DX12_CPU_DESCRIPTOR_HANDLE slot(
			m_srvHeap->GetCPUDescriptorHandleForHeapStart(), 4 * k + 3, m_srvInc);
		my_device->CreateShaderResourceView(tex.Get(), &srv, slot);

		m_textures.push_back(tex);
		m_asyncUploadKeep.push_back(upload);
	}

	// ─── 4. Placeholder: shadow SRV (слот 4k+1) ───
	{
		D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
		sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		sv.Format = DXGI_FORMAT_R32_FLOAT;
		sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		sv.Texture2D.MipLevels = 1;
		CD3DX12_CPU_DESCRIPTOR_HANDLE slot(
			m_srvHeap->GetCPUDescriptorHandleForHeapStart(), 4 * k + 1, m_srvInc);
		my_device->CreateShaderResourceView(m_shadowMap.Get(), &sv, slot);
	}

	// ─── 5. Submit decode в пул ───
	AsyncTextureJob job;
	job.textureId = k;
	job.future = m_pool->submit([wpath = path]() -> RawImage
		{
			int len = WideCharToMultiByte(CP_UTF8, 0, wpath.c_str(), -1,
				nullptr, 0, nullptr, nullptr);
			std::string p(len, '\0');
			WideCharToMultiByte(CP_UTF8, 0, wpath.c_str(), -1,
				p.data(), len, nullptr, nullptr);
			p.pop_back();

			int w = 0, h = 0, c = 0;
			unsigned char* px = stbi_load(p.c_str(), &w, &h, &c, 4);

			RawImage img;
			if (px) {
				img.pixels.assign(px, px + w * h * 4);
				img.width = w;
				img.height = h;
				stbi_image_free(px);
			}
			return img;
		});

	m_pendingTextures.push_back(std::move(job));
	return k;
}

void Game3::PollAsyncTextures()
{
	using Microsoft::WRL::ComPtr;

	for (auto it = m_pendingTextures.begin(); it != m_pendingTextures.end(); )
	{
		if (it->future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
		{
			++it;
			continue;
		}

		RawImage img = it->future.get();
		if (img.pixels.empty())
		{
			OutputDebugStringA("[AsyncTex] decode failed\n");
			it = m_pendingTextures.erase(it);
			continue;
		}

		// === Создать отдельный command list для upload ===
		ComPtr<ID3D12CommandAllocator>    alloc;
		ComPtr<ID3D12GraphicsCommandList> cmd;

		my_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
		my_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
			alloc.Get(), nullptr, IID_PPV_ARGS(&cmd));

		// === Создать текстуру + upload ===
		ComPtr<ID3D12Resource> tex, upload;
		// CreateTextureWithMips должен принимать внешний cmd list:
		// если нет — используй временный обход через m_commandList (см. примечание)
		// Здесь предполагается, что CreateTextureWithMips сам умеет с внешним cmd.
		// Если нет — используй текущий m_commandList (см. ниже)

		cmd->Close();
		ID3D12CommandList* lists[] = { cmd.Get() };
		m_commandQueue->ExecuteCommandLists(1, lists);
		WaitforPreviousFrame();

		// === Обновить SRV ===
		D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
		srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
		srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		srv.Texture2D.MipLevels = (UINT)-1;
		CD3DX12_CPU_DESCRIPTOR_HANDLE slot(
			m_srvHeap->GetCPUDescriptorHandleForHeapStart(),
			4 * it->textureId, m_srvInc);
		my_device->CreateShaderResourceView(tex.Get(), &srv, slot);

		m_textures.push_back(tex);
		m_asyncUploadKeep.push_back(upload);

		char buf[128];
		sprintf_s(buf, "[AsyncTex] uploaded %dx%d, slot %u\n",
			img.width, img.height, it->textureId);
		OutputDebugStringA(buf);

		it = m_pendingTextures.erase(it);
	}
}

Game3::Mesh Game3::BuildTerrainMesh(std::vector<Vertex>& verts, std::vector<UINT32>& idx)
{
	const int N = TerrainGridSize;
	const float step = TerrainWorldSize / (N - 1);

	const UINT baseVertex = (UINT)verts.size();
	const UINT baseIndex = (UINT)idx.size();

	verts.reserve(verts.size() + N * N);
	idx.reserve(idx.size() + (N - 1) * (N - 1) * 6);

	for (int z = 0; z < N; ++z)
	{
		for (int x = 0; x < N; ++x)
		{
			float wx = x * step - TerrainWorldSize * 0.5f;
			float wz = z * step - TerrainWorldSize * 0.5f;
			float wy = SampleHeight(wx, wz);

			float hL = SampleHeight(wx - step, wz);
			float hR = SampleHeight(wx + step, wz);
			float hD = SampleHeight(wx, wz - step);
			float hU = SampleHeight(wx, wz + step);
			DirectX::XMVECTOR n = DirectX::XMVector3Normalize(DirectX::XMVectorSet(hL - hR, 2.0f * step, hD - hU, 0.0f));
			DirectX::XMFLOAT3 nF; DirectX::XMStoreFloat3(&nF, n);

			float u = wx * 0.1f;
			float v = wz * 0.1f;

			DirectX::XMFLOAT4 col;
			float t = (wy + 1.0f) / 4.0f;
			if (t < 0.3f) col = { 0.3f, 0.6f, 0.2f, 1.0f };
			else if (t < 0.7f) col = { 0.5f, 0.4f, 0.3f, 1.0f };
			else               col = { 0.9f, 0.9f, 0.95f, 1.0f };

			verts.push_back({ {wx, wy, wz}, col, {u, v}, nF, {1, 0, 0, 1} });
		}
	}

	for (int z = 0; z < N - 1; ++z)
		for (int x = 0; x < N - 1; ++x)
		{
			UINT32 a = z * N + x;
			UINT32 b = a + 1;
			UINT32 c = a + N;
			UINT32 d = c + 1;
			idx.push_back(a); idx.push_back(c); idx.push_back(b);
			idx.push_back(b); idx.push_back(c); idx.push_back(d);
		}

	Mesh m;
	m.indexCount = (UINT)idx.size() - baseIndex;
	m.firstIndex = baseIndex;
	m.baseVertex = (INT)baseVertex;
	return m;
}
void Game3::GenerateHeightmap(int seed)
{
	m_heightmap.resize(TerrainMapSize * TerrainMapSize);

	const float step = TerrainWorldSize / (TerrainMapSize - 1);

	// Параллельно по строкам
	if (m_pool)
	{
		m_pool->ParallelFor((uint32_t)TerrainMapSize, 8, [&](uint32_t b, uint32_t e)
			{
				for (uint32_t z = b; z < e; ++z)
				{
					for (int x = 0; x < TerrainMapSize; ++x)
					{
						float wx = x * step - TerrainWorldSize * 0.5f;
						float wz = z * step - TerrainWorldSize * 0.5f;

						// FBM 4 октавы, амплитуда 4 м
						float h = FBM(wx * 0.15f, wz * 0.15f, seed, 4);
						h = (h - 0.5f) * 8.0f;        // -4..+4
						m_heightmap[z * TerrainMapSize + x] = -1.0f + h;   // пол на -1, горы до +3
					}
				}
			});
	}
	else
	{
		for (int z = 0; z < TerrainMapSize; ++z)
			for (int x = 0; x < TerrainMapSize; ++x)
			{
				float wx = x * step - TerrainWorldSize * 0.5f;
				float wz = z * step - TerrainWorldSize * 0.5f;
				float h = FBM(wx * 0.15f, wz * 0.15f, seed, 4);
				h = (h - 0.5f) * 8.0f;
				m_heightmap[z * TerrainMapSize + x] = -1.0f + h;
			}
	}

	std::cout << "Heightmap generated: " << TerrainMapSize << "x" << TerrainMapSize << "\n";
}
float Game3::SampleHeight(float x, float z) const
{
	if (m_heightmap.empty()) return -1.0f;

	// Мировые → индексы [0, TerrainMapSize-1]
	float fx = (x / TerrainWorldSize + 0.5f) * (TerrainMapSize - 1);
	float fz = (z / TerrainWorldSize + 0.5f) * (TerrainMapSize - 1);

	// Clamp за пределами
	if (fx < 0 || fx >= TerrainMapSize - 1 || fz < 0 || fz >= TerrainMapSize - 1)
		return -1.0f;

	int x0 = (int)fx, z0 = (int)fz;
	int x1 = (x0 + 1 < TerrainMapSize) ? x0 + 1 : x0;
	int z1 = (z0 + 1 < TerrainMapSize) ? z0 + 1 : z0;

	float tx = fx - x0, tz = fz - z0;

	float h00 = m_heightmap[z0 * TerrainMapSize + x0];
	float h10 = m_heightmap[z0 * TerrainMapSize + x1];
	float h01 = m_heightmap[z1 * TerrainMapSize + x0];
	float h11 = m_heightmap[z1 * TerrainMapSize + x1];

	return (h00 * (1 - tx) + h10 * tx) * (1 - tz) +
		(h01 * (1 - tx) + h11 * tx) * tz;
}
float Game3::GroundHeight(float x, float z)
{
	return SampleHeight(x, z);
}

void Game3::UpdateController(float dt, bool focused)
{
	using namespace DirectX;
	m_ctl.moving = m_ctl.run = false;
	if (!focused || m_foxes.empty()) return;
	m_ctl.foxIndex = (std::min)(m_ctl.foxIndex, (int)m_foxes.size() - 1);

	FoxInstance& fox = m_foxes[m_ctl.foxIndex];
	SceneObject& o = m_objects[fox.sceneObj];

	float ix = 0, iz = 0;
	if (GetAsyncKeyState('S') & 0x8000) iz += 1;
	if (GetAsyncKeyState('W') & 0x8000) iz -= 1;
	if (GetAsyncKeyState('D') & 0x8000) ix += 1;
	if (GetAsyncKeyState('A') & 0x8000) ix -= 1;

	// базис камеры на плоскости XZ
	float fx = sinf(m_cam.yaw), fz = -cosf(m_cam.yaw);
	float rx = fz, rz = -fx;
	float dx = fx * iz + rx * ix, dz = fz * iz + rz * ix;
	float len = sqrtf(dx * dx + dz * dz);

	m_ctl.moving = len > 0.01f;
	m_ctl.run = m_ctl.moving && (GetAsyncKeyState(VK_SHIFT) & 0x8000);

	if (m_ctl.moving)
	{
		dx /= len; dz /= len;
		float speed = m_ctl.run ? m_ctl.speedRun : m_ctl.speedWalk;
		o.pos.x += dx * speed * dt;
		o.pos.z += dz * speed * dt;

		float target = atan2f(dx, dz) + m_modelYawOffset;
		float diff = target - o.rot.y;
		while (diff > XM_PI) diff -= XM_2PI;
		while (diff < -XM_PI) diff += XM_2PI;
		o.rot.y += diff * (std::min)(1.0f, m_ctl.turnSpeed * dt);
	}

	// столкновения с кубами (meshId 0): выталкиваем по оси с меньшим проникновением
	for (const SceneObject& b : m_objects)
	{
		if (b.meshId != 0) continue;
		float h = 0.5f * b.scale + m_ctl.radius;
		float ddx = o.pos.x - b.pos.x, ddz = o.pos.z - b.pos.z;
		if (fabsf(ddx) < h && fabsf(ddz) < h)
		{
			float px = h - fabsf(ddx), pz = h - fabsf(ddz);
			if (px < pz) o.pos.x += (ddx > 0 ? px : -px);
			else         o.pos.z += (ddz > 0 ? pz : -pz);
		}
	}

	// прыжок на E — через уже существующий цикл падения
	bool e = (GetAsyncKeyState('E') & 0x8000) != 0;
	if (e && !m_ePrev && !fox.falling) {
		o.pos.y += 0.02f;
		o.vel.y = 4.0f;
		fox.falling = true;
	}
	m_ePrev = e;
}