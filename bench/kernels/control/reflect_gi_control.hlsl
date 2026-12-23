RaytracingAccelerationStructure scene : register(t0);
RWStructuredBuffer<float4> origins : register(u1);
RWStructuredBuffer<float4> radiance : register(u2);

static const float TMIN = 0.001;
static const float TMAX = 1000.0;
static const int BOUNCES = 2;

struct Surface
{
    float3 albedo;
    float roughness;
};

Surface surface_for(uint prim)
{
    float3 tint = float3(0.8, 0.7, 0.6);
    Surface s = { tint, 0.25 };
    return s;
}

float schlick(float cosine, float f0)
{
    return f0 + (1.0 - f0) * pow(1.0 - cosine, 5.0);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void trace_gi(uint3 dtid : SV_DispatchThreadID)
{
    uint idx = dtid.x;
    float4 o = origins[idx];

    float3 dir = normalize(float3(0.1, 1.0, 0.2));
    float3 accum = float3(0.0, 0.0, 0.0);
    float3 throughput = float3(1.0, 1.0, 1.0);
    float3 pos = o.xyz;

    for (int bounce = 0; bounce < BOUNCES; bounce += 1)
    {
        RayDesc ray;
        ray.Origin = pos;
        ray.TMin = TMIN;
        ray.Direction = dir;
        ray.TMax = TMAX;

        RayQuery<RAY_FLAG_NONE> q;
        q.TraceRayInline(scene, 0u, 0xFFu, ray);
        while (q.Proceed())
        {
            if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE)
                q.CommitNonOpaqueTriangleHit();
        }

        if (!(q.CommittedStatus() == COMMITTED_TRIANGLE_HIT))
        {
            accum += throughput * float3(0.5, 0.7, 1.0);
        }
        else
        {
            float t = q.CommittedRayT();
            uint prim = q.CommittedPrimitiveIndex();
            Surface surf = surface_for(prim);
            float ndl = saturate(dot(dir, float3(0.0, 1.0, 0.0)));
            float fresnel = schlick(ndl, 0.04);
            accum += throughput * surf.albedo * ndl * fresnel;
            throughput = throughput * surf.albedo;
            pos = pos + dir * t;
        }
    }

    uint lanes = WaveActiveSum(1u);
    radiance[idx] = float4(accum.x, accum.y, accum.z, float(lanes));
}
