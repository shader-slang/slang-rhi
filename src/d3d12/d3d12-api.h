#pragma once

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <D3D12MemAlloc.h>

// CheckFeatureSupport1 (ID3D12Device16) needs the headers from Agility SDK 1.620 or newer.
#if defined(D3D12_SDK_VERSION) && D3D12_SDK_VERSION >= 620
#define SLANG_RHI_D3D12_HAS_CHECK_FEATURE_SUPPORT1 1
#else
#define SLANG_RHI_D3D12_HAS_CHECK_FEATURE_SUPPORT1 0
#endif

// Native linear algebra (Shader Model 6.10) needs the headers from Agility SDK 1.621 or newer.
#if defined(D3D12_SDK_VERSION) && D3D12_SDK_VERSION >= 621
#define SLANG_RHI_D3D12_HAS_LINEAR_ALGEBRA 1
#else
#define SLANG_RHI_D3D12_HAS_LINEAR_ALGEBRA 0
#endif
