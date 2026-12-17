#ifndef LIGHTING_HLSL
#define LIGHTING_HLSL

// Голая модель света: Lambert N·L + затухание по расстоянию.
// Spot — угловой конус. Sphere — обычный точечный источник (радиус источника
// больше не используется). Без wrap-diffuse, edge-soft, source radius и т.п.

// LOD_Quad и LOD_Splat повёрнуты к камере, и их нормаль о направлении на свет ничего не говорит.
#ifdef LIGHT_IGNORES_NORMAL
#define LAMBERT(normal, L) 1.0
#else
#define LAMBERT(normal, L) max(dot(normal, L), 0.0)
#endif

struct Light {
    float4 position_radius;   // xyz = позиция; w = радиус источника (не читается), у directional — число каскадов
    float4 direction_angle;   // xyz = направление конуса; w = tan(полуугла)
    float4 color_power;       // rgb = цвет; a = мощность
    int4   light_info;        // x = тип; y = cameraOffset; z = asfloat(maxRange)
};

// Квадратичное затухание: гладко гаснет к границе maxRange.
float distanceAttenuation(float dist, float maxRange)
{
    float a = saturate(1.0 - dist / maxRange);
    return a * a;
}

// L    = нормализованное направление от точки к источнику (toLight / dist)
// dist = расстояние до источника
float computeSpotLight(float3 normal, Light light, float3 L, float dist, float maxRange)
{
    float3 spotDir = normalize(light.direction_angle.xyz);   // куда «смотрит» источник
    float  tanHalf = abs(light.direction_angle.w);
    float  cosHalf = rsqrt(1.0 + tanHalf * tanHalf);         // cos(полуугла конуса)

    // Косинус угла между осью конуса и направлением от источника к точке (-L).
    float cosFrag = dot(-L, spotDir);

    // Мягкая граница конуса в пределах небольшого угла у края.
    float cone = smoothstep(cosHalf, cosHalf + 0.02, cosFrag);
    if (cone <= 0.0) return 0.0;

    float NdotL = LAMBERT(normal, L);
    float atten = distanceAttenuation(dist, maxRange);

    return NdotL * cone * atten * light.color_power.a;
}

float computePointLight(float3 normal, Light light, float3 L, float dist, float maxRange)
{
    float NdotL = LAMBERT(normal, L);
    float atten = distanceAttenuation(dist, maxRange);

    return NdotL * atten * light.color_power.a;
}

// Directional: ни позиции, ни затухания — только Lambert N·L по всей сцене.
// L уже = направление К свету (= -direction источника), нормализован.
float computeDirectionalLight(float3 normal, Light light, float3 L)
{
    float NdotL = LAMBERT(normal, L);
    return NdotL * light.color_power.a;
}

// Слои теневого массива источника начинаются с cameraOffset и лежат так, как их раскладывает
// LightDataModule: у солнца — каскады подряд, у сферы — шесть граней в порядке getCubeFace.
struct ShadowCamera { float4x4 view; float4x4 proj; };

int getCubeFace(float3 dir)
{
    float3 a = abs(dir);
    if (a.x >= a.y && a.x >= a.z) return dir.x > 0.0 ? 0 : 1;
    if (a.y >= a.x && a.y >= a.z) return dir.y > 0.0 ? 2 : 3;
    return dir.z > 0.0 ? 4 : 5;
}

float4 worldToShadowClip(StructuredBuffer<ShadowCamera> cameras, float3 worldPos, int slot)
{
    ShadowCamera cam = cameras[slot];
    return mul(cam.proj, mul(cam.view, float4(worldPos, 1.0)));
}

// Слой, в который источник отрисовал точку, и её клип-позиция в нём; -1 — слоя нет. Буфер камер
// приходит параметром: lighting.hlsl включают и шейдеры без него.
int shadowSlot(StructuredBuffer<ShadowCamera> cameras, Light light, float3 worldPos, out float4 clip)
{
    clip = float4(0.0, 0.0, 0.0, 1.0);
    int type         = light.light_info.x;
    int cameraOffset = light.light_info.y;
    if (cameraOffset < 0) return -1;

    if (type == 2)
    {
        int cascadeCount = max((int)light.position_radius.w, 1);
        for (int c = 0; c < cascadeCount; ++c)
        {
            int    slot    = cameraOffset + c;
            float4 cascade = worldToShadowClip(cameras, worldPos, slot);
            float3 ndc     = cascade.xyz / cascade.w;
            if (all(abs(ndc.xy) <= 1.0) && ndc.z >= 0.0 && ndc.z <= 1.0)
            {
                clip = cascade;
                return slot;
            }
        }
        return -1;
    }

    int slot = type == 1 ? cameraOffset + getCubeFace(worldPos - light.position_radius.xyz) : cameraOffset;
    clip = worldToShadowClip(cameras, worldPos, slot);
    return slot;
}

#endif
