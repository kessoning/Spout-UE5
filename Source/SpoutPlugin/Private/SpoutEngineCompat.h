// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * The RHI calls whose form differs between the engine versions this plugin builds for, in one place.
 *
 * Every check is UE_VERSION_OLDER_THAN, never ENGINE_MINOR_VERSION alone, so a later major version takes the newest
 * form. Behaviour that differs by version, such as the native transitions of 5.3 to 5.5 or the submission wait of 5.3
 * (SpoutD3DUtils.cpp), stays with the code it belongs to and is checked the same way.
 */
#pragma once

#include "CoreMinimal.h"
#include "Misc/EngineVersionComparison.h"
#include "RHICommandList.h"
#include "RHIResources.h"

#if PLATFORM_WINDOWS
#include "ID3D12DynamicRHI.h"
#endif

namespace SpoutEngineCompat
{
	/** Creates a texture: on the command list from 5.8, through the global call before. */
	inline FTextureRHIRef CreateTexture(FRHICommandListBase& RHICmdList, const FRHITextureCreateDesc& Desc)
	{
#if UE_VERSION_OLDER_THAN(5, 8, 0)
		return RHICreateTexture(Desc);
#else
		return RHICmdList.CreateTexture(Desc);
#endif
	}

	/** Points a texture reference at Texture: on the command list from 5.4, through the global call before. */
	inline void UpdateTextureReference(FRHICommandListBase& RHICmdList, FRHITextureReference* Reference, FRHITexture* Texture)
	{
#if UE_VERSION_OLDER_THAN(5, 4, 0)
		RHIUpdateTextureReference(Reference, Texture);
#else
		RHICmdList.UpdateTextureReference(Reference, Texture);
#endif
	}

	/** Points a texture reference back at nothing: its own call from 5.7, an update to null before. */
	inline void ClearTextureReference(FRHITextureReference* Reference)
	{
#if UE_VERSION_OLDER_THAN(5, 7, 0)
		RHIUpdateTextureReference(Reference, nullptr);
#else
		RHIClearTextureReference(Reference);
#endif
	}

#if PLATFORM_WINDOWS
	/**
	 * Queues a wait of Unreal's graphics queue on a D3D12 fence that another device signals. RHI thread.
	 *
	 * From 5.8 the call takes an optional CPU-side "has signalled" flag. None is passed: every caller waits for a value
	 * whose copy has already completed, either observed on the CPU or proven before the slot was published, so the queue
	 * waits on the fence itself and finds it reached.
	 */
	inline void QueueWaitManualFence(FRHICommandListImmediate& RHICmdList, ID3D12Fence* Fence, uint64 Value)
	{
#if UE_VERSION_OLDER_THAN(5, 8, 0)
		GetID3D12DynamicRHI()->RHIWaitManualFence(RHICmdList, Fence, Value);
#else
		GetID3D12DynamicRHI()->RHIWaitManualFence(RHICmdList, Fence, Value, TSharedPtr<std::atomic<bool>>());
#endif
	}
#endif
}
