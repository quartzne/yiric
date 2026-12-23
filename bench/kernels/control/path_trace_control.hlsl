RaytracingAccelerationStructure scene : register(t0);
RWStructuredBuffer<float4> origins : register(u1);
RWStructuredBuffer<float4> radiance : register(u2);
RWStructuredBuffer<uint> material_ids : register(u3);

static const float TMIN = 0.001;
static const float TMAX = 1000.0;
static const int MAX_BOUNCE = 4;

struct PathState
{
    float3 throughput;
    float3 accum;
};

float3 sky(float3 dir)
{
    float t = saturate(dir.y * 0.5 + 0.5);
    return lerp(float3(1.0, 1.0, 1.0), float3(0.5, 0.7, 1.0), t);
}

float3 material_albedo(uint id)
{
    float f = float(id % 8u) * 0.125;
    return float3(0.9 - f * 0.4, 0.8 - f * 0.3, 0.7 + f * 0.2);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void path_trace(uint3 dtid : SV_DispatchThreadID)
{
    uint idx = dtid.x;
    float4 o = origins[idx];

    PathState state = { float3(1.0, 1.0, 1.0), float3(0.0, 0.0, 0.0) };
    float3 pos = o.xyz;
    float3 dir = normalize(float3(0.0, 1.0, 0.0));

    for (int bounce = 0; bounce < MAX_BOUNCE; bounce += 1)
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
            state.accum += state.throughput * sky(dir);
            bounce = MAX_BOUNCE;
        }
        else
        {
            float t = q.CommittedRayT();
            uint prim = q.CommittedPrimitiveIndex();
            uint mat = material_ids[prim];
            float3 albedo = material_albedo(mat);
            state.throughput = state.throughput * albedo;
            pos = pos + dir * t;
            dir = normalize(dir + float3(0.01, 0.02, 0.03));
        }
    }

    radiance[idx] = float4(state.accum.x, state.accum.y, state.accum.z, 1.0);
}
