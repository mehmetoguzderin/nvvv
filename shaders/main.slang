#if defined(PNANOVDB_HDDA)
#undef PNANOVDB_HDDA
#endif
#ifndef PNANOVDB_ADDRESS_64
#define PNANOVDB_ADDRESS_64
#endif
#include <nanovdb/PNanoVDB.h>

struct CameraUBO
{
    float4x4 viewProj;

    float4 cameraPos_time;   
    float4 lightDir_pad;     
    float4 shadowParams;     
};

[[vk::binding(0, 0)]]
ConstantBuffer<CameraUBO> gCamera;


[[vk::binding(1, 0)]]
pnanovdb_buf_t gNanoVDB;


[[vk::binding(2, 0)]]
RaytracingAccelerationStructure gTLAS;

struct VSOut
{
    float4 position : SV_Position;
    float3 worldPos : TEXCOORD0;
    float3 normal   : TEXCOORD1;
    float3 color    : COLOR0;

    nointerpolation float3 aabbMin : TEXCOORD2;
    nointerpolation float3 aabbMax : TEXCOORD3;
};

static const uint kCubesPerMesh = 8;
static const uint kVertsPerCube = 24; 
static const uint kTrisPerCube  = 12; 

static const uint kMaxVerts = kCubesPerMesh * kVertsPerCube;
static const uint kMaxTris  = kCubesPerMesh * kTrisPerCube;

static const uint kUpperTableDim = 32;
static const uint kUpperTableSize = kUpperTableDim * kUpperTableDim * kUpperTableDim; 
static const uint kUpperMaskWords = kUpperTableSize / 32; 

float4 normalizePlane(float4 p)
{
    float len2 = dot(p.xyz, p.xyz);
    if (len2 <= 0.0f) return p;
    float invLen = rsqrt(len2);
    return p * invLen;
}

bool aabbInsideFrustum(float3 mn, float3 mx, float4 planes[6])
{
    
    float3 c = 0.5f * (mn + mx);
    float3 e = 0.5f * (mx - mn);

    [unroll]
    for (uint i = 0; i < 6; ++i)
    {
        float3 n = planes[i].xyz;
        float d  = planes[i].w;

        float3 s = float3(n.x >= 0.0f ? 1.0f : -1.0f,
                          n.y >= 0.0f ? 1.0f : -1.0f,
                          n.z >= 0.0f ? 1.0f : -1.0f);

        float3 p = c + e * s; 
        if (dot(n, p) + d < 0.0f)
            return false;
    }
    return true;
}

uint upperMaskWord(pnanovdb_upper_handle_t upper, uint wordIdx)
{
    
    pnanovdb_address_t addr = pnanovdb_address_offset(upper.address, PNANOVDB_UPPER_OFF_CHILD_MASK + 4u * wordIdx);
    return pnanovdb_read_uint32(gNanoVDB, addr);
}

pnanovdb_lower_handle_t upperChild(pnanovdb_grid_type_t gridType, pnanovdb_upper_handle_t upper, uint childIdx)
{
    return pnanovdb_upper_get_child(gridType, gNanoVDB, upper, childIdx);
}

struct TaskPayload
{
    uint upperIndex;
    uint visibleCount;

    
    
    
    
    uint meshGroupCount;

    uint pad1;

    
    uint mask[kUpperMaskWords];
};

groupshared TaskPayload gPayload;
groupshared float4 gPlanes[6];

[shader("task")]
[numthreads(64, 1, 1)]
void taskMain(uint3 tid : SV_GroupThreadID, uint3 groupID : SV_GroupID)
{
    
    pnanovdb_grid_handle_t grid;
    grid.address = pnanovdb_address_null();

    pnanovdb_grid_type_t gridType = pnanovdb_grid_get_grid_type(gNanoVDB, grid);

    
    pnanovdb_tree_handle_t tree = pnanovdb_grid_get_tree(gNanoVDB, grid);
    pnanovdb_uint64_t upperOffset = pnanovdb_tree_get_node_offset_upper(gNanoVDB, tree);
    pnanovdb_address_t upperBase = pnanovdb_address_offset64(tree.address, upperOffset);
    pnanovdb_uint64_t upperStride = (pnanovdb_uint64_t)PNANOVDB_GRID_TYPE_GET(gridType, upper_size);

    const uint upperIndex = groupID.x;
    pnanovdb_address_t upperAddr = pnanovdb_address_offset64_product(upperBase, upperStride, upperIndex);
    pnanovdb_upper_handle_t upper;
    upper.address = upperAddr;

    
    for (uint i = tid.x; i < kUpperMaskWords; i += 64)
    {
        gPayload.mask[i] = 0;
    }

    if (tid.x == 0)
    {
        gPayload.upperIndex = upperIndex;
        gPayload.visibleCount = 0;
        gPayload.meshGroupCount = 0;
        gPayload.pad1 = 0;

        
        float4x4 m = gCamera.viewProj;
        float4 row0 = m[0];
        float4 row1 = m[1];
        float4 row2 = m[2];
        float4 row3 = m[3];

        gPlanes[0] = normalizePlane(row3 + row0); 
        gPlanes[1] = normalizePlane(row3 - row0); 
        gPlanes[2] = normalizePlane(row3 + row1); 
        gPlanes[3] = normalizePlane(row3 - row1); 
        gPlanes[4] = normalizePlane(row2);        
        gPlanes[5] = normalizePlane(row3 - row2); 
    }

    GroupMemoryBarrierWithGroupSync();

    
    for (uint childIdx = tid.x; childIdx < kUpperTableSize; childIdx += 64)
    {
        uint word = childIdx >> 5;
        uint bit  = childIdx & 31;

        uint cm = upperMaskWord(upper, word);
        if (((cm >> bit) & 1u) == 0u)
            continue;

        pnanovdb_lower_handle_t lower = upperChild(gridType, upper, childIdx);
        if (pnanovdb_address_is_null(lower.address))
            continue;

        
        pnanovdb_coord_t bmin = pnanovdb_lower_get_bbox_min(gNanoVDB, lower);
        pnanovdb_coord_t bmax = pnanovdb_lower_get_bbox_max(gNanoVDB, lower);

        float3 mn = float3((float)bmin.x, (float)bmin.y, (float)bmin.z);
        float3 mx = float3((float)(bmax.x + 1), (float)(bmax.y + 1), (float)(bmax.z + 1));

        if (aabbInsideFrustum(mn, mx, gPlanes))
        {
            
            InterlockedOr(gPayload.mask[word], (1u << bit));
        }
    }

    GroupMemoryBarrierWithGroupSync();

    
    if (tid.x == 0)
    {
        uint sum = 0;
        [loop]
        for (uint w = 0; w < kUpperMaskWords; ++w)
        {
            sum += countbits(gPayload.mask[w]);
        }
        gPayload.visibleCount = sum;
        gPayload.meshGroupCount = (sum + (kCubesPerMesh - 1)) / kCubesPerMesh;
    }

    GroupMemoryBarrierWithGroupSync();

    
    
    DispatchMesh(gPayload.meshGroupCount, 1, 1, gPayload);
}

uint nthSetBit32(uint bits, uint n)
{
    
    
    for (uint b = 0; b < 32; ++b)
    {
        if (((bits >> b) & 1u) != 0u)
        {
            if (n == 0) return b;
            n--;
        }
    }
    return 0;
}

uint visibleToChildIndex(in TaskPayload payload, uint visibleIdx)
{
    
    
    uint idx = visibleIdx;
    [loop]
    for (uint w = 0; w < kUpperMaskWords; ++w)
    {
        uint bits = payload.mask[w];
        uint c = countbits(bits);
        if (idx < c)
        {
            uint bit = nthSetBit32(bits, idx);
            return w * 32 + bit;
        }
        idx -= c;
    }
    return 0;
}

void emitFace(
    uint faceIndex,
    float3 n,
    float3 p0, float3 p1, float3 p2, float3 p3,
    float3 baseColor,
    float3 aabbMin,
    float3 aabbMax,
    uint vBase,
    out vertices VSOut vertices[kMaxVerts],
    out indices uint3 tris[kMaxTris])
{
    
    float3 nn = -n;

    uint fv = vBase + faceIndex * 4;
    uint ft = (vBase / 24) * 12 + faceIndex * 2;

    vertices[fv + 0].worldPos = p0;
    vertices[fv + 1].worldPos = p1;
    vertices[fv + 2].worldPos = p2;
    vertices[fv + 3].worldPos = p3;

    vertices[fv + 0].normal = nn;
    vertices[fv + 1].normal = nn;
    vertices[fv + 2].normal = nn;
    vertices[fv + 3].normal = nn;

    vertices[fv + 0].color = baseColor;
    vertices[fv + 1].color = baseColor;
    vertices[fv + 2].color = baseColor;
    vertices[fv + 3].color = baseColor;

    vertices[fv + 0].aabbMin = aabbMin;
    vertices[fv + 1].aabbMin = aabbMin;
    vertices[fv + 2].aabbMin = aabbMin;
    vertices[fv + 3].aabbMin = aabbMin;

    vertices[fv + 0].aabbMax = aabbMax;
    vertices[fv + 1].aabbMax = aabbMax;
    vertices[fv + 2].aabbMax = aabbMax;
    vertices[fv + 3].aabbMax = aabbMax;

    vertices[fv + 0].position = mul(gCamera.viewProj, float4(p0, 1.0f));
    vertices[fv + 1].position = mul(gCamera.viewProj, float4(p1, 1.0f));
    vertices[fv + 2].position = mul(gCamera.viewProj, float4(p2, 1.0f));
    vertices[fv + 3].position = mul(gCamera.viewProj, float4(p3, 1.0f));

    tris[ft + 0] = uint3(fv + 0, fv + 1, fv + 2);
    tris[ft + 1] = uint3(fv + 0, fv + 2, fv + 3);
}

[shader("mesh")]
[outputtopology("triangle")]
[numthreads(1, 1, 1)]
void meshMain(
    in payload TaskPayload payload,
    uint3 groupID : SV_GroupID,
    out vertices VSOut vertices[kMaxVerts],
    out indices uint3 triangles[kMaxTris])
{
    
    pnanovdb_grid_handle_t grid;
    grid.address = pnanovdb_address_null();

    pnanovdb_grid_type_t gridType = pnanovdb_grid_get_grid_type(gNanoVDB, grid);
    pnanovdb_tree_handle_t tree = pnanovdb_grid_get_tree(gNanoVDB, grid);
    pnanovdb_uint64_t upperOffset = pnanovdb_tree_get_node_offset_upper(gNanoVDB, tree);
    pnanovdb_address_t upperBase = pnanovdb_address_offset64(tree.address, upperOffset);
    pnanovdb_uint64_t upperStride = (pnanovdb_uint64_t)PNANOVDB_GRID_TYPE_GET(gridType, upper_size);

    pnanovdb_address_t upperAddr = pnanovdb_address_offset64_product(upperBase, upperStride, payload.upperIndex);
    pnanovdb_upper_handle_t upper;
    upper.address = upperAddr;

    uint baseVisible = groupID.x * kCubesPerMesh;
    if (baseVisible >= payload.visibleCount)
    {
        SetMeshOutputCounts(0, 0);
        return;
    }

    uint cubeCount = min(kCubesPerMesh, payload.visibleCount - baseVisible);
    uint vertCount = cubeCount * kVertsPerCube;
    uint triCount  = cubeCount * kTrisPerCube;

    SetMeshOutputCounts(vertCount, triCount);

    [loop]
    for (uint c = 0; c < cubeCount; ++c)
    {
        uint visibleIdx = baseVisible + c;     
        uint childIdx = visibleToChildIndex(payload, visibleIdx);

        pnanovdb_lower_handle_t lower = upperChild(gridType, upper, childIdx);

        pnanovdb_coord_t bmin = pnanovdb_lower_get_bbox_min(gNanoVDB, lower);
        pnanovdb_coord_t bmax = pnanovdb_lower_get_bbox_max(gNanoVDB, lower);

        float3 mn = float3((float)bmin.x, (float)bmin.y, (float)bmin.z);
        float3 mx = float3((float)(bmax.x + 1), (float)(bmax.y + 1), (float)(bmax.z + 1));

        
        float3 corners[8];
        corners[0] = float3(mn.x, mn.y, mn.z);
        corners[1] = float3(mx.x, mn.y, mn.z);
        corners[2] = float3(mx.x, mx.y, mn.z);
        corners[3] = float3(mn.x, mx.y, mn.z);
        corners[4] = float3(mn.x, mn.y, mx.z);
        corners[5] = float3(mx.x, mn.y, mx.z);
        corners[6] = float3(mx.x, mx.y, mx.z);
        corners[7] = float3(mn.x, mx.y, mx.z);

        float3 center = 0.5f * (mn + mx);
        float3 baseColor = saturate(0.55f + 0.02f * center);

        uint vBase = c * kVertsPerCube;

        
        emitFace(0, float3(0,0,1),  corners[4], corners[5], corners[6], corners[7], baseColor, mn, mx, vBase, vertices, triangles);
        
        emitFace(1, float3(0,0,-1), corners[0], corners[3], corners[2], corners[1], baseColor, mn, mx, vBase, vertices, triangles);
        
        emitFace(2, float3(1,0,0),  corners[1], corners[2], corners[6], corners[5], baseColor, mn, mx, vBase, vertices, triangles);
        
        emitFace(3, float3(-1,0,0), corners[0], corners[4], corners[7], corners[3], baseColor, mn, mx, vBase, vertices, triangles);
        
        emitFace(4, float3(0,1,0),  corners[3], corners[7], corners[6], corners[2], baseColor, mn, mx, vBase, vertices, triangles);
        
        emitFace(5, float3(0,-1,0), corners[0], corners[1], corners[5], corners[4], baseColor, mn, mx, vBase, vertices, triangles);
    }
}

float computeShadow(float3 worldPos, float3 N, float3 L)
{
    RayDesc ray;
    ray.Origin    = worldPos + N * 0.02f; 
    ray.Direction = L;
    ray.TMin      = gCamera.shadowParams.x;
    ray.TMax      = gCamera.shadowParams.y;

    RayQuery<RAY_FLAG_NONE> q;
    q.TraceRayInline(
        gTLAS,
        RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE,
        0xFF,
        ray);

    while (q.Proceed()) { }

    return (q.CommittedStatus() == COMMITTED_NOTHING) ? 1.0f : 0.2f;
}

bool rayBoxEnterExit(float3 ro, float3 rd, float3 mn, float3 mx, out float tEnter, out float tExit)
{
    const float kEps = 1e-8f;

    float tmin = -1e30f;
    float tmax =  1e30f;

    
    if (abs(rd.x) < kEps)
    {
        if (ro.x < mn.x || ro.x > mx.x) { tEnter = 0.0f; tExit = 0.0f; return false; }
    }
    else
    {
        float inv = 1.0f / rd.x;
        float t0 = (mn.x - ro.x) * inv;
        float t1 = (mx.x - ro.x) * inv;
        if (t0 > t1) { float tmp = t0; t0 = t1; t1 = tmp; }
        tmin = max(tmin, t0);
        tmax = min(tmax, t1);
        if (tmax < tmin) { tEnter = 0.0f; tExit = 0.0f; return false; }
    }

    
    if (abs(rd.y) < kEps)
    {
        if (ro.y < mn.y || ro.y > mx.y) { tEnter = 0.0f; tExit = 0.0f; return false; }
    }
    else
    {
        float inv = 1.0f / rd.y;
        float t0 = (mn.y - ro.y) * inv;
        float t1 = (mx.y - ro.y) * inv;
        if (t0 > t1) { float tmp = t0; t0 = t1; t1 = tmp; }
        tmin = max(tmin, t0);
        tmax = min(tmax, t1);
        if (tmax < tmin) { tEnter = 0.0f; tExit = 0.0f; return false; }
    }

    
    if (abs(rd.z) < kEps)
    {
        if (ro.z < mn.z || ro.z > mx.z) { tEnter = 0.0f; tExit = 0.0f; return false; }
    }
    else
    {
        float inv = 1.0f / rd.z;
        float t0 = (mn.z - ro.z) * inv;
        float t1 = (mx.z - ro.z) * inv;
        if (t0 > t1) { float tmp = t0; t0 = t1; t1 = tmp; }
        tmin = max(tmin, t0);
        tmax = min(tmax, t1);
        if (tmax < tmin) { tEnter = 0.0f; tExit = 0.0f; return false; }
    }

    tEnter = tmin;
    tExit = tmax;
    return (tExit > 0.0f);
}

struct PSOut
{
    float4 color : SV_Target0;
    float  depth : SV_Depth;
};

[shader("fragment")]
PSOut fragmentMain(VSOut input)
{
    PSOut o;
    o.color = float4(0, 0, 0, 0);
    o.depth = 1.0f;

    float3 camPos = gCamera.cameraPos_time.xyz;

    
    float3 exitPos = input.worldPos;
    float3 toExit = exitPos - camPos;
    float distToExit = length(toExit);
    if (distToExit <= 1e-6f)
    {
        discard;
        return o;
    }

    float3 rd = toExit / distToExit;

    
    float tEnter = 0.0f;
    float tExit = 0.0f;
    if (!rayBoxEnterExit(camPos, rd, input.aabbMin, input.aabbMax, tEnter, tExit))
    {
        discard;
        return o;
    }

    
    tExit = min(tExit, distToExit);

    const float kRayBias = 1e-4f;

    
    float t0 = max(tEnter, 0.0f);
    if (t0 > 0.0f) { t0 += kRayBias; } 

    float t1 = tExit - kRayBias;
    if (t1 <= t0)
    {
        discard;
        return o;
    }

    
    pnanovdb_grid_handle_t grid;
    grid.address = pnanovdb_address_null();

    pnanovdb_grid_type_t gridType = pnanovdb_grid_get_grid_type(gNanoVDB, grid);
    pnanovdb_tree_handle_t tree = pnanovdb_grid_get_tree(gNanoVDB, grid);
    pnanovdb_root_handle_t root = pnanovdb_tree_get_root(gNanoVDB, tree);

    pnanovdb_readaccessor_t acc;
    pnanovdb_readaccessor_init(acc, root);

    float tHit = 0.0f;
    float v = 0.0f;
    bool hit = pnanovdb_hdda_zero_crossing(gridType, gNanoVDB, acc, camPos, t0, rd, t1, tHit, v);

    
    if (!(hit && tHit >= t0 && tHit <= t1))
    {
        discard;
        return o;
    }

    float3 hitPos = camPos + rd * tHit;

    
    float4 clip = mul(gCamera.viewProj, float4(hitPos, 1.0f));
    if (clip.w <= 0.0f)
    {
        discard;
        return o;
    }
    float depth = clip.z / clip.w;

    
    if (depth < 0.0f || depth > 1.0f)
    {
        discard;
        return o;
    }
    o.depth = depth;

    float3 L = normalize(gCamera.lightDir_pad.xyz);
    float3 N = normalize(-rd);

    float shadow = clamp(computeShadow(hitPos, N, L), 0.0f, 1.0f);
    float ndotl = max(dot(N, L), 0.0f);

    float3 base = input.color;
    float3 ambient = base * 0.08f;
    float3 diffuse = base * (0.35f + 0.65f * ndotl) * (shadow * 0.1f + 0.9f) * depth;

    o.color = float4(ambient + diffuse, 1.0f);
    return o;
}
