RaytracingAccelerationStructure scene : register(t0);
RWStructuredBuffer<float4> origins : register(u1);
RWStructuredBuffer<uint> visibility : register(u2);

static const float RAY_TMIN = 0.001;
static const float RAY_TMAX = 1000.0;

[shader("compute")]
[numthreads(64, 1, 1)]
void trace_visibility(uint3 dtid : SV_DispatchThreadID)
{
    uint idx = dtid.x;
    float4 o = origins[idx];

    RayDesc ray;
    ray.Origin = o.xyz;
    ray.TMin = RAY_TMIN;
    ray.Direction = float3(0.0, 1.0, 0.0);
    ray.TMax = RAY_TMAX;

    RayQuery<RAY_FLAG_NONE> q;
    q.TraceRayInline(scene, 0u, 0xFFu, ray);
    while (q.Proceed())
    {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE)
            q.CommitNonOpaqueTriangleHit();
    }

    visibility[idx] = (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) ? 0u : 1u;
}
