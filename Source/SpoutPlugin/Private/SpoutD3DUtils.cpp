// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Implements the RHI transition helpers used before a resource is handed to work outside Unreal's command lists.
 */
#include "SpoutD3DUtils.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "ID3D12DynamicRHI.h"
#include "RHICommandList.h"
#include "Runtime/Launch/Resources/Version.h"

void TransitionSpoutInteropTexture(FRHICommandListImmediate& RHICmdList, FRHITexture* Texture, ERHIAccess Before, ERHIAccess After)
{
	RHICmdList.Transition(FRHITransitionInfo(Texture, Before, After));
#if ENGINE_MINOR_VERSION < 6
	// 5.3-5.5 HandleResourceTransitions ignores ordinary graphics-only transitions:
	// native barriers are normally inferred by the next RHI draw/copy. Here the next
	// copy is external, so use its public D3D12 interface to force that barrier.
	D3D12_RESOURCE_STATES NativeState;
	if (After == ERHIAccess::CopySrc) NativeState = D3D12_RESOURCE_STATE_COPY_SOURCE;
	else if (After == ERHIAccess::CopyDest) NativeState = D3D12_RESOURCE_STATE_COPY_DEST;
	else
	{
		check(After == ERHIAccess::SRVGraphics || After == ERHIAccess::SRVMask);
		NativeState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
	}
	TRefCountPtr<FRHITexture> KeepAlive(Texture);
	RHICmdList.EnqueueLambda([KeepAlive, NativeState](FRHICommandListImmediate& Cmd)
	{
		GetID3D12DynamicRHI()->RHITransitionResource(Cmd, KeepAlive, NativeState, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES);
	});
#endif
}

void SubmitSpoutInteropTransitions(FRHICommandListImmediate& RHICmdList)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(Spout_SubmitInteropTransitions);
	RHICmdList.ImmediateFlush(EImmediateFlushType::FlushRHIThreadFlushResources);
#if ENGINE_MINOR_VERSION >= 4
	// FlushRHIThread only drains translation. The D3D12 submission thread may
	// still hold those payloads while work on another queue or device overtakes them.
	GetID3D12DynamicRHI()->RHIRunOnQueue(ED3D12RHIRunOnQueueType::Graphics, [](ID3D12CommandQueue*) {}, true);
#else
	// 5.3 exposes no public submission-only fence. Its idle wait also drains
	// the submission queue; correctness costs a GPU synchronization here.
	RHICmdList.BlockUntilGPUIdle();
#endif
}
