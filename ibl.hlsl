cbuffer IblCB : register(b0)
{
    float4 fRight;
    float4 fUp;
    float4 fFwd;
    float4 prm;          // x = roughness
};

TextureCube<float4> g_src : register(t0);
SamplerState g_lin : register(s0);

static const float PI = 3.14159265f;

struct VOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };

VOut VSFull(uint id : SV_VertexID)
{
    float2 t = float2((id << 1) & 2, id & 2);
    VOut o;
    o.uv  = t;
    o.pos = float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}

float3 FaceDir(float2 uv)
{
    float2 ndc = float2(uv.x * 2 - 1, 1 - uv.y * 2);
    return normalize(fFwd.xyz + ndc.x * fRight.xyz + ndc.y * fUp.xyz);
}

// то же небо, что в SkyColor, но БЕЗ солнечного диска (солнце даёт прямой свет)
float3 SkyEnv(float3 dir)
{
    float3 zenith  = float3(0.03f, 0.06f, 0.18f);
    float3 horizon = float3(0.55f, 0.38f, 0.42f);
    float3 ground  = float3(0.10f, 0.10f, 0.13f);
    float h = dir.y;
    float3 col = lerp(horizon, zenith, pow(saturate(h), 0.5f));
    col = lerp(col, ground, saturate(-h * 4.0f));
    return pow(col, 2.2f);
}

float4 PSEnv(VOut i) : SV_TARGET
{
    return float4(SkyEnv(FaceDir(i.uv)), 1);
}

// ---- диффузная свёртка ----
float4 PSIrr(VOut i) : SV_TARGET
{
    float3 N = FaceDir(i.uv);
    float3 up = abs(N.y) < 0.999f ? float3(0, 1, 0) : float3(1, 0, 0);
    float3 T = normalize(cross(up, N));
    float3 B = cross(N, T);

    float3 sum = 0;
    float n = 0;
    const float dPhi = 2.0f * PI / 64.0f;
    const float dTh  = 0.5f * PI / 16.0f;
    [loop] for (float phi = 0; phi < 2.0f * PI; phi += dPhi)
    {
        [loop] for (float th = 0; th < 0.5f * PI; th += dTh)
        {
            float3 t = float3(sin(th) * cos(phi), sin(th) * sin(phi), cos(th));
            float3 L = t.x * T + t.y * B + t.z * N;
            sum += g_src.SampleLevel(g_lin, L, 0).rgb * cos(th) * sin(th);
            n += 1;
        }
    }
    return float4(PI * sum / n, 1);
}

// ---- GGX importance sampling ----
float RadicalInverse(uint bits)
{
    bits = reversebits(bits);
    return float(bits) * 2.3283064365386963e-10f;
}
float2 Hammersley(uint i, uint N) { return float2(float(i) / N, RadicalInverse(i)); }

float3 ImportanceSampleGGX(float2 Xi, float3 N, float rough)
{
    float a = rough * rough;
    float phi = 2.0f * PI * Xi.x;
    float cosT = sqrt((1.0f - Xi.y) / (1.0f + (a * a - 1.0f) * Xi.y));
    float sinT = sqrt(1.0f - cosT * cosT);
    float3 H = float3(cos(phi) * sinT, sin(phi) * sinT, cosT);

    float3 up = abs(N.z) < 0.999f ? float3(0, 0, 1) : float3(1, 0, 0);
    float3 T = normalize(cross(up, N));
    float3 B = cross(N, T);
    return normalize(T * H.x + B * H.y + N * H.z);
}

float4 PSPref(VOut i) : SV_TARGET
{
    float3 N = FaceDir(i.uv);
    float3 V = N;
    float rough = prm.x;
    if (rough < 0.001f)
        return float4(g_src.SampleLevel(g_lin, N, 0).rgb, 1);

    float3 sum = 0;
    float w = 0;
    [loop] for (uint k = 0; k < 128; ++k)
    {
        float3 H = ImportanceSampleGGX(Hammersley(k, 128), N, rough);
        float3 L = normalize(2.0f * dot(V, H) * H - V);
        float NdotL = dot(N, L);
        if (NdotL > 0)
        {
            sum += min(g_src.SampleLevel(g_lin, L, 0).rgb, 10.0f) * NdotL;   // min: защита от fireflies
            w += NdotL;
        }
    }
    return float4(sum / max(w, 1e-4f), 1);
}

// ---- BRDF LUT ----
float GSchlick(float NdotX, float k) { return NdotX / (NdotX * (1.0f - k) + k); }

float4 PSLut(VOut i) : SV_TARGET
{
    float NdotV = clamp(i.uv.x, 0.001f, 1.0f);
    float rough = clamp(i.uv.y, 0.001f, 1.0f);

    float3 V = float3(sqrt(1.0f - NdotV * NdotV), 0, NdotV);
    float3 N = float3(0, 0, 1);
    float A = 0, B = 0;
    float k = rough * rough / 2.0f;

    [loop] for (uint s = 0; s < 256; ++s)
    {
        float3 H = ImportanceSampleGGX(Hammersley(s, 256), N, rough);
        float3 L = normalize(2.0f * dot(V, H) * H - V);
        float NdotL = saturate(L.z);
        float NdotH = saturate(H.z);
        float VdotH = saturate(dot(V, H));
        if (NdotL > 0)
        {
            float G = GSchlick(NdotV, k) * GSchlick(NdotL, k);
            float Gvis = G * VdotH / (NdotH * NdotV);
            float Fc = pow(1.0f - VdotH, 5.0f);
            A += (1.0f - Fc) * Gvis;
            B += Fc * Gvis;
        }
    }
    return float4(A / 256.0f, B / 256.0f, 0, 1);
}