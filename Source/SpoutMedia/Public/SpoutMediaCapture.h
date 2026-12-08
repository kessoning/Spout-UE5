// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#pragma once

#include "CoreMinimal.h"
#include "MediaCapture.h"

#include "SpoutMediaCapture.generated.h"

/**
 * The Media Capture of a Spout Media Output. Each captured frame goes through the Spout send path from inside the
 * capture's render pass, with no readback: the Media Framework's own output texture is not used.
 */
UCLASS(BlueprintType, meta = (DisplayName = "Spout Media Capture"))
class SPOUTMEDIA_API USpoutMediaCapture : public UMediaCapture
{
	GENERATED_BODY()

public:
	/** The sender this capture publishes, or None when it is not capturing. */
	UFUNCTION(BlueprintPure, Category = "Spout")
	FName GetSenderName() const { return ActiveSenderName; }

protected:
	//~ UMediaCapture interface
	virtual bool InitializeCapture() override;
	virtual bool PostInitializeCaptureViewport(TSharedPtr<FSceneViewport>& InSceneViewport) override;
	virtual bool PostInitializeCaptureRenderTarget(UTextureRenderTarget2D* InRenderTarget) override;
	virtual bool UpdateSceneViewportImpl(TSharedPtr<FSceneViewport>& InSceneViewport) override;
	virtual bool UpdateRenderTargetImpl(UTextureRenderTarget2D* InRenderTarget) override;
	virtual void StopCaptureImpl(bool bAllowPendingFrameToBeProcess) override;
	virtual bool ShouldCaptureRHIResource() const override { return true; }
	virtual TSharedPtr<FMediaCaptureUserData, ESPMode::ThreadSafe> GetCaptureFrameUserData_GameThread() override;
	virtual FIntPoint GetCustomOutputSize(const FIntPoint& InSize) const override;
	virtual EMediaCaptureResourceType GetCustomOutputResourceType() const override;
	using UMediaCapture::OnCustomCapture_RenderingThread;
	virtual void OnCustomCapture_RenderingThread(FRDGBuilder& GraphBuilder, const FCaptureBaseData& InBaseData,
		TSharedPtr<FMediaCaptureUserData, ESPMode::ThreadSafe> InUserData, FRDGTextureRef InSourceTexture, FRDGTextureRef OutputTexture,
		const FRHICopyTextureInfo& CopyInfo, FVector2D CropU, FVector2D CropV) override;

	//~ UObject interface
	virtual void BeginDestroy() override;

private:
	/** Closes the sender this capture opened, if any. Game thread. */
	void CloseActiveSender();

	/** The sender opened by this capture (game thread). */
	FName ActiveSenderName;

	/** Whether the capture source is a viewport, whose image holds display values (game thread). */
	bool bCapturingViewport = false;
};
