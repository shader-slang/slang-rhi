#!/usr/bin/env bash
# Builds the Phase 0 descriptor heap spike.
# Requires: a Vulkan SDK (VULKAN_SDK set) with headers >= 1.4.340 and SPIR-V tools, a C++17 compiler, and slangc.
# SLANGC defaults to the slang fetched by the slang-rhi build.
set -euo pipefail
cd "$(dirname "$0")"
ROOT=../..
SLANGC=${SLANGC:-$(ls $ROOT/build/_deps/slang-src/bin/slangc* 2>/dev/null | head -1)}
CXX=${CXX:-clang++}
if [ -d "$VULKAN_SDK/Bin" ]; then SPIRV_BIN=${SPIRV_BIN:-$VULKAN_SDK/Bin}; else SPIRV_BIN=${SPIRV_BIN:-$VULKAN_SDK/bin}; fi
mkdir -p out

S="-target spirv -profile spirv_1_5 -entry main -stage compute"
H="-capability spvDescriptorHeapEXT -spirv-unified-descriptor-heap-stride"
"$SLANGC" shaders/mapping.slang   $S -o out/mapping.spv
"$SLANGC" shaders/mapping.slang   $S -DOUT_BASE=16 -o out/mapping16.spv
"$SLANGC" shaders/perf.slang      $S -o out/perf.spv
"$SLANGC" shaders/as_mapped.slang $S -o out/as_mapped.spv
"$SLANGC" shaders/direct.slang    $S $H -o out/direct.spv
"$SLANGC" shaders/direct.slang    $S $H -DWITH_AS -o out/direct_as.spv

# Q5c/Q5d: rewrite Slang's acceleration structure heap access into the descriptor-typed form that
# SPIRV-Tools v2026.5 requires (OpLoad of OpTypeAccelerationStructureKHR from ResourceHeapEXT) instead of
# Slang's current uint64 load + OpConvertUToAccelerationStructureKHR.
#   sizeof:  heap array stride = OpConstantSizeOfEXT(OpTypeAccelerationStructureKHR)
#   unified: heap array stride = max(sizeof(image), sizeof(buffer)), same as the other resource heap arrays
"$SPIRV_BIN/spirv-dis" out/direct_as.spv | tr -d '\r' > out/direct_as.spvasm
for v in sizeof unified; do
  if [ "$v" = sizeof ]; then STRIDE='%as_size'; else STRIDE='%42'; fi
  sed -e "s|OpDecorate %_runtimearr_ulong ArrayStride 8|OpDecorateId %_runtimearr_as ArrayStrideIdEXT $STRIDE|" \
      -e "/^%_runtimearr_ulong = OpTypeRuntimeArray %ulong\$/d" \
      -e "s|^\( *\)%135 = OpTypeAccelerationStructureKHR|\1%135 = OpTypeAccelerationStructureKHR\n%as_size = OpConstantSizeOfEXT %uint %135\n%_runtimearr_as = OpTypeRuntimeArray %135|" \
      -e "s|%_runtimearr_ulong %slang_resourceHeap|%_runtimearr_as %slang_resourceHeap|" \
      -e "s|%134 = OpLoad %ulong %133|%136 = OpLoad %135 %133|" \
      -e "/%136 = OpConvertUToAccelerationStructureKHR/d" \
      out/direct_as.spvasm > "out/direct_as_desc_$v.spvasm"
  if ! grep -q "%_runtimearr_as %slang_resourceHeap" "out/direct_as_desc_$v.spvasm"; then
    echo "AS SPIR-V rewrite failed (Slang output changed?)"
    exit 1
  fi
  "$SPIRV_BIN/spirv-as" --target-env vulkan1.3 "out/direct_as_desc_$v.spvasm" -o "out/direct_as_desc_$v.spv"
  "$SPIRV_BIN/spirv-val" --target-env vulkan1.3 "out/direct_as_desc_$v.spv"
done

case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*)
    "$CXX" -std=c++17 -O2 -I"$VULKAN_SDK/Include" spike.cpp "$VULKAN_SDK/Lib/vulkan-1.lib" -o out/spike.exe ;;
  *)
    "$CXX" -std=c++17 -O2 -I"$VULKAN_SDK/include" spike.cpp -L"$VULKAN_SDK/lib" -lvulkan -o out/spike ;;
esac
echo "Built. Run: out/spike[.exe] --shader-dir out [--as-variant raw|desc-sizeof|desc-unified]"
