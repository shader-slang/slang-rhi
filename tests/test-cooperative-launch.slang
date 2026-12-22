// test-cooperative-launch.slang - Kernels for cooperative launch. computeMain uses a grid-wide barrier, legal only
// with a cooperative launch; the others need no barrier (and no <cooperative_groups.h>), so they compile with any
// CUDA toolkit and test the launch path itself.

// Slang has no grid-wide barrier intrinsic; use the CUDA cooperative groups API directly.
void gridSync()
{
    __target_switch
    {
    case cuda:
        __requirePrelude("#include <cooperative_groups.h>");
        __intrinsic_asm "cooperative_groups::this_grid().sync()";
    }
}

uniform RWStructuredBuffer<uint> buffer;
uniform uint groupCount;

// Each group writes its index + 1, then (after the grid barrier) thread 0 sums all of them.
// Without co-residency of every group, the barrier deadlocks or the sum misses groups.
[shader("compute")]
[numthreads(256, 1, 1)]
void computeMain(uint3 tid: SV_DispatchThreadID, uint3 gid: SV_GroupID, uint3 gtid: SV_GroupThreadID)
{
    if (gtid.x == 0)
        buffer[gid.x] = gid.x + 1;
    gridSync();
    if (tid.x == 0)
    {
        uint sum = 0;
        for (uint i = 0; i < groupCount; i++)
            sum += buffer[i];
        buffer[groupCount] = sum;
    }
}

// Each group writes its index + 1 and atomically adds it to buffer[groupCount]. No grid barrier, so this needs
// no co-residency; it checks that a cooperative launch runs every group with the bound parameters.
[shader("compute")]
[numthreads(256, 1, 1)]
void computeGroupSum(uint3 gid: SV_GroupID, uint3 gtid: SV_GroupThreadID)
{
    if (gtid.x == 0)
    {
        buffer[gid.x] = gid.x + 1;
        uint previous;
        InterlockedAdd(buffer[groupCount], gid.x + 1, previous);
    }
}

// The value each group contributes, chosen by specialization.
interface IGroupValue
{
    uint value(uint groupIndex);
}

struct ScaledGroupIndex : IGroupValue
{
    uint scale;
    uint value(uint groupIndex) { return (groupIndex + 1) * scale; }
}

// As computeGroupSum, but the group values come from an interface parameter, so the program is specializable.
[shader("compute")]
[numthreads(256, 1, 1)]
void computeSpecialized(
    uint3 gid: SV_GroupID,
    uint3 gtid: SV_GroupThreadID,
    uniform IGroupValue groupValue)
{
    if (gtid.x == 0)
    {
        uint value = groupValue.value(gid.x);
        buffer[gid.x] = value;
        uint previous;
        InterlockedAdd(buffer[groupCount], value, previous);
    }
}

// As computeGroupSum, but everything comes from entry-point parameters of mixed size and alignment.
[shader("compute")]
[numthreads(256, 1, 1)]
void computeEntryPointParams(
    uint3 gid: SV_GroupID,
    uint3 gtid: SV_GroupThreadID,
    uniform uint scale,
    uniform RWStructuredBuffer<uint> groupBuffer,
    uniform uint count)
{
    if (gtid.x == 0)
    {
        uint value = (gid.x + 1) * scale;
        groupBuffer[gid.x] = value;
        uint previous;
        InterlockedAdd(groupBuffer[count], value, previous);
    }
}
