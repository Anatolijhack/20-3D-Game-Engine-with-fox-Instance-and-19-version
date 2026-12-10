cbuffer Params : register(b0)
{
    float4x4 mvp;
    float4x4 world;
    float time;
    float pulse;
    float mode;
    float pad;              // debug cascades (F4)
    float4 lightDir;
    float4 camPos;
    float4 material;        // x = metallic, y = roughness, z = cascade index (для shadow pass)
};

// ★ BoneCB удалён — теперь используется StructuredBuffer g_bones

// === Instancing: fox data ===
struct FoxInstanceGPU
{
    float4x4 mvp;
    float4x4 world;
    float4x4 lightMvp[3];
    float4   material;      // per-instance (не используется в PSMain, но оставлен на будущее)
    float4   boneRange;     // x = bone offset
};

StructuredBuffer<FoxInstanceGPU> g_foxInstances : register(t8);
StructuredBuffer<float4x4>       g_bones        : register(t9);

struct SkinVSInput
{
    float3 position    : POSITION;
    float3 normal      : NORMAL;
    float2 uv          : TEXCOORD0;
    uint4  boneIds     : BLENDINDICES;
    float4 weights     : BLENDWEIGHT;
    uint   instanceId  : SV_InstanceID;
};

struct Light
{
    float3 pos;   float range;
    float3 color; float intensity;
};

cbuffer LightCB : register(b1)
{
    float4 ambientColor;
    int    lightCount;
    float3 _lpad;
    Light  lights[8];
    float4x4 lightVP[3];
    float4   splits;
};

Texture2D               g_texture    : register(t0);
Texture2DArray<float>   g_shadow     : register(t1);
Texture2D               g_normal     : register(t2);
Texture2D               g_mr         : register(t3);
Texture2D<float>        g_ssao       : register(t4);
SamplerState            g_sampler    : register(s0);
SamplerComparisonState  g_shadowSamp : register(s1);
TextureCube             g_irr        : register(t5);
TextureCube             g_pre        : register(t6);
Texture2D<float2>       g_lut        : register(t7);
SamplerState            g_clampS     : register(s2);

static const float ENV_MIPS = 6.0f;
static const float PI = 3.14159265f;

struct VSInput
{
    float3 position : POSITION;
    float4 color    : COLOR;
    float2 uv       : TEXCOORD0;
    float3 normal   : NORMAL;
    float4 tangent  : TANGENT;
};

struct PSInput
{
    float4 position  : SV_POSITION;
    float4 color     : COLOR;
    float2 uv        : TEXCOORD0;
    float3 normal    : TEXCOORD1;
    float3 worldPos  : TEXCOORD2;
    float4 tangent   : TEXCOORD3;
    float  viewDepth : TEXCOORD4;
};

float4 PSPrepass(PSInput i) : SV_TARGET
{
    return float4(normalize(i.normal), 1.0f / i.position.w);
}

PSInput VSMain(VSInput i)
{
    PSInput o;
    float scale = 1.0f + pulse * sin(time * 4.0f);
    float4 localPos = float4(i.position * scale, 1.0f);

    float4 wp = mul(localPos, world);
    o.position = mul(localPos, mvp);
    o.worldPos = wp.xyz;
    o.normal   = normalize(mul(i.normal, (float3x3)world));
    o.tangent  = float4(normalize(mul(i.tangent.xyz, (float3x3)world)), i.tangent.w);
    o.color    = i.color;
    o.uv       = i.uv;
    o.viewDepth = o.position.w;
    return o;
}

float4 VSShadow(VSInput i) : SV_POSITION
{
    float scale = 1.0f + pulse * sin(time * 4.0f);
    return mul(float4(i.position * scale, 1.0f), mvp);
}

// ---------------- небо ----------------
struct SkyVSOut
{
    float4 pos : SV_POSITION;
    float2 ndc : TEXCOORD0;
};

SkyVSOut VSSky(uint id : SV_VertexID)
{
    float2 uv = float2((id << 1) & 2, id & 2);
    SkyVSOut o;
    o.pos = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 1.0f, 1.0f);
    o.ndc = o.pos.xy;
    return o;
}

float3 SkyColor(float3 dir)
{
    float3 zenith  = float3(0.03f, 0.06f, 0.18f);
    float3 horizon = float3(0.55f, 0.38f, 0.42f);
    float3 ground  = float3(0.10f, 0.10f, 0.13f);

    float h = dir.y;
    float3 col = lerp(horizon, zenith, pow(saturate(h), 0.5f));
    col = lerp(col, ground, saturate(-h * 4.0f));

    float3 S = normalize(-lightDir.xyz);
    float sd = saturate(dot(dir, S));
    col += float3(1.0f, 0.85f, 0.6f) * (pow(sd, 400.0f) * 2.0f + pow(sd, 8.0f) * 0.25f);

    return pow(col, 2.2f);
}

float4 PSSky(SkyVSOut i) : SV_TARGET
{
    float4 w = mul(float4(i.ndc, 1.0f, 1.0f), mvp);
    float3 dir = normalize(w.xyz / w.w - camPos.xyz);
    return float4(SkyColor(dir), 1.0f);
}

int SelectCascade(float viewDepth)
{
    return viewDepth < splits.x ? 0 : (viewDepth < splits.y ? 1 : 2);
}

float SampleShadowCascade(int c, float3 worldPos, float bias)
{
    float4 lp = mul(float4(worldPos, 1.0f), lightVP[c]);
    float3 p  = lp.xyz / lp.w;
    float2 uv = float2(p.x * 0.5f + 0.5f, -p.y * 0.5f + 0.5f);

    if (uv.x < 0 || uv.x > 1 || uv.y < 0 || uv.y > 1 || p.z > 1.0f)
        return 1.0f;

    const float texel = 1.0f / 1024.0f;
    float sum = 0.0f;
    [unroll] for (int y = -1; y <= 1; ++y)
        [unroll] for (int x = -1; x <= 1; ++x)
            sum += g_shadow.SampleCmpLevelZero(g_shadowSamp,
                       float3(uv + float2(x, y) * texel, c),
                       p.z - bias);
    return sum / 9.0f;
}

float ShadowFactor(float3 worldPos, float viewDepth, float biasBase)
{
    int c = SelectCascade(viewDepth);

    float cascadeEnd   = c == 0 ? splits.x : (c == 1 ? splits.y : splits.z);
    float cascadeStart = c == 0 ? 0.0       : (c == 1 ? splits.x : splits.y);

    float blendZone  = (cascadeEnd - cascadeStart) * 0.15;
    float blendStart = cascadeEnd - blendZone;

    float bias = biasBase * (1.0f + c);

    if (viewDepth > blendStart && c < 2)
    {
        float t  = saturate((viewDepth - blendStart) / blendZone);
        float s0 = SampleShadowCascade(c,     worldPos, bias);
        float s1 = SampleShadowCascade(c + 1, worldPos, bias * 1.2f);
        return lerp(s0, s1, t);
    }

    return SampleShadowCascade(c, worldPos, bias);
}

// ---------------- PBR ----------------
float DistributionGGX(float NdotH, float a)
{
    float a2 = a * a;
    float d = NdotH * NdotH * (a2 - 1.0f) + 1.0f;
    return a2 / (PI * d * d + 1e-6f);
}

float GeometrySchlick(float NdotX, float k)
{
    return NdotX / (NdotX * (1.0f - k) + k);
}

float3 FresnelSchlick(float cosTheta, float3 F0)
{
    return F0 + (1.0f - F0) * pow(1.0f - saturate(cosTheta), 5.0f);
}

float3 FresnelSchlickRoughness(float cosTheta, float3 F0, float roughness)
{
    return F0 + (max(float3(1 - roughness, 1 - roughness, 1 - roughness), F0) - F0)
              * pow(1.0f - saturate(cosTheta), 5.0f);
}

float3 PBR(float3 N, float3 V, float3 L, float3 radiance,
           float3 albedo, float metallic, float roughness)
{
    float3 H = normalize(V + L);
    float NdotL = saturate(dot(N, L));
    float NdotV = max(dot(N, V), 1e-4f);
    float NdotH = saturate(dot(N, H));
    float HdotV = saturate(dot(H, V));

    float3 F0 = lerp(float3(0.04f, 0.04f, 0.04f), albedo, metallic);

    float D = DistributionGGX(NdotH, roughness * roughness);
    float k = (roughness + 1.0f) * (roughness + 1.0f) / 8.0f;
    float G = GeometrySchlick(NdotV, k) * GeometrySchlick(NdotL, k);
    float3 F = FresnelSchlick(HdotV, F0);

    float3 specular = (D * G * F) / (4.0f * NdotV * NdotL + 1e-4f);
    float3 kD = (1.0f - F) * (1.0f - metallic);
    return (kD * albedo / PI + specular) * radiance * NdotL;
}

float4 PSMain(PSInput i) : SV_TARGET
{
    if (mode > 0.5f)
    {
        float d = length(i.uv * 2.0f - 1.0f);
        float b = saturate(1.0f - d);
        b *= b;
        return float4(pow(i.color.rgb, 2.2f) * 3.0f, i.color.a * b);
    }

    if (pad > 0.5f)
    {
        int c = SelectCascade(i.viewDepth);
        float3 col = c == 0 ? float3(1, 0, 0) : (c == 1 ? float3(0, 1, 0) : float3(0, 0, 1));

        float cascadeEnd   = c == 0 ? splits.x : (c == 1 ? splits.y : splits.z);
        float cascadeStart = c == 0 ? 0.0       : (c == 1 ? splits.x : splits.y);
        float blendZone    = (cascadeEnd - cascadeStart) * 0.15;
        float blendStart   = cascadeEnd - blendZone;

        if (i.viewDepth > blendStart && c < 2)
        {
            float t = saturate((i.viewDepth - blendStart) / blendZone);
            float3 nextCol = c == 0 ? float3(0, 1, 0) : float3(0, 0, 1);
            col = lerp(col, nextCol, t);
        }

        float shadow = ShadowFactor(i.worldPos, i.viewDepth, 0.0015f);
        return float4(col * (0.2f + 0.8f * shadow), 1.0f);
    }

    float3 Ng = normalize(i.normal);
    float3 T  = normalize(i.tangent.xyz - Ng * dot(Ng, i.tangent.xyz));
    float3 Bt = cross(Ng, T) * i.tangent.w;
    float3 nt = g_normal.Sample(g_sampler, i.uv).xyz * 2.0f - 1.0f;
    float3 N  = normalize(T * nt.x + Bt * nt.y + Ng * nt.z);

    float3 V = normalize(camPos.xyz - i.worldPos);

    float3 albedo = pow(i.color.rgb, 2.2f) * g_texture.Sample(g_sampler, i.uv).rgb;

    float3 orm = g_mr.Sample(g_sampler, i.uv).rgb;
    float metallic  = saturate(material.x * orm.b);
    float roughness = clamp(material.y * orm.g, 0.04f, 1.0f);

    float ssao = g_ssao.Load(int3((int2)i.position.xy, 0)).r;
    float ao = orm.r * ssao;

    float3 Lo = 0;

    float shadow = ShadowFactor(i.worldPos + Ng * 0.03f, i.viewDepth, 0.0015f);
    float3 sunL = normalize(-lightDir.xyz);
    float3 sunRadiance = float3(1.0f, 0.95f, 0.85f) * 3.0f * shadow;
    Lo += PBR(N, V, sunL, sunRadiance, albedo, metallic, roughness);

    for (int k = 0; k < lightCount; ++k)
    {
        float3 Lv = lights[k].pos - i.worldPos;
        float dist = length(Lv);
        float3 L = Lv / max(dist, 1e-4f);

        float att = saturate(1.0f - dist / lights[k].range);
        att *= att;

        float3 radiance = lights[k].color * lights[k].intensity * att * PI;
        Lo += PBR(N, V, L, radiance, albedo, metallic, roughness);
    }

    float NdotV = max(dot(N, V), 0.0f);
    float3 F0 = lerp(float3(0.04f, 0.04f, 0.04f), albedo, metallic);
    float3 F  = FresnelSchlickRoughness(NdotV, F0, roughness);
    float3 kD = (1.0f - F) * (1.0f - metallic);

    float3 irradiance = g_irr.SampleLevel(g_clampS, N, 0).rgb;
    float3 diffuseIBL = irradiance * albedo * kD;

    float3 R = reflect(-V, N);
    float3 pre = g_pre.SampleLevel(g_clampS, R, roughness * (ENV_MIPS - 1.0f)).rgb;
    float2 brdf = g_lut.SampleLevel(g_clampS, float2(NdotV, roughness), 0).rg;
    float3 specIBL = pre * (F0 * brdf.x + brdf.y);

    float3 ambient = (diffuseIBL + specIBL) * ao;
    float3 color = ambient + Lo;
    return float4(color, 1.0f);
}

// ============================================================
// === SKINNING (Instanced) ===================================
// ============================================================

float4x4 GetBoneMatrix(uint instanceId, uint boneId)
{
    uint offset = (uint)g_foxInstances[instanceId].boneRange.x;
    return g_bones[offset + boneId];
}

float4x4 BlendBonesInst(uint instanceId, uint4 ids, float4 w)
{
    return GetBoneMatrix(instanceId, ids.x) * w.x
         + GetBoneMatrix(instanceId, ids.y) * w.y
         + GetBoneMatrix(instanceId, ids.z) * w.z
         + GetBoneMatrix(instanceId, ids.w) * w.w;
}

PSInput VSSkin(SkinVSInput i)
{
    FoxInstanceGPU inst = g_foxInstances[i.instanceId];

    float4x4 M = BlendBonesInst(i.instanceId, i.boneIds, i.weights);

    float4 p  = mul(float4(i.position, 1.0f), M);
    float3 n  = mul(i.normal, (float3x3)M);
    float4 wp = mul(p, inst.world);

    PSInput o;
    o.position  = mul(p, inst.mvp);
    o.worldPos  = wp.xyz;
    o.normal    = normalize(mul(n, (float3x3)inst.world));
    o.tangent   = float4(normalize(cross(o.normal, float3(0, 1, 0.001f))), 1.0f);
    o.color     = float4(1, 1, 1, 1);
    o.uv        = i.uv;
    o.viewDepth = o.position.w;
    return o;
}

float4 VSSkinShadow(SkinVSInput i) : SV_POSITION
{
    FoxInstanceGPU inst = g_foxInstances[i.instanceId];

    float4x4 M = BlendBonesInst(i.instanceId, i.boneIds, i.weights);
    float4 p = mul(float4(i.position, 1.0f), M);

    // cascade index передаётся через material.z из C++
    uint cascade = clamp((uint)material.z, 0u, 2u);
    return mul(p, inst.lightMvp[cascade]);
}

PSInput VSSkinPrepass(SkinVSInput i)
{
    FoxInstanceGPU inst = g_foxInstances[i.instanceId];

    float4x4 M = BlendBonesInst(i.instanceId, i.boneIds, i.weights);
    float4 p = mul(float4(i.position, 1.0f), M);
    float3 n = mul(i.normal, (float3x3)M);

    PSInput o;
    o.position  = mul(p, inst.mvp);
    o.worldPos  = mul(p, inst.world).xyz;
    o.normal    = normalize(mul(n, (float3x3)inst.world));
    o.tangent   = float4(1, 0, 0, 1);
    o.color     = float4(1, 1, 1, 1);
    o.uv        = i.uv;
    o.viewDepth = o.position.w;
    return o;
}

struct DbgOut { float4 pos : SV_POSITION; float4 col : COLOR; };
DbgOut VSDbg(float3 p : POSITION, float4 c : COLOR)
{
    DbgOut o; o.pos = mul(float4(p, 1), mvp); o.col = c; return o;
}
float4 PSDbg(DbgOut i) : SV_TARGET { return i.col; }