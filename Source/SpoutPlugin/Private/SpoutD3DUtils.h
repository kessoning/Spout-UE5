// Copyright (c) 2025-2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Declares the RHI transition helpers for resources a Spout copy touches outside Unreal's own command lists: the
 * shared slots the native D3D11 device reads and writes, and the sources and destinations Unreal copies to and from
 * them.
 */
#pragma once

#include "CoreMinimal.h"
#include "RHIAccess.h"

class FRHICommandListImmediate;
class FRHITexture;

/** Submit UE transitions through the native submission thread before external queue use. */
void SubmitSpoutInteropTransitions(FRHICommandListImmediate& RHICmdList);

/** Transition UE tracking and, on 5.3-5.5, force the native state before external access. */
void TransitionSpoutInteropTexture(FRHICommandListImmediate& RHICmdList, FRHITexture* Texture, ERHIAccess Before, ERHIAccess After);
