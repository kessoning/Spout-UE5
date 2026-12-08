// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutNativeDevice.h"

#if PLATFORM_WINDOWS
#include "SpoutLimits.h"
#include "SpoutModule.h"
#include "Containers/StringConv.h"
#include "DynamicRHI.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "RHIGlobals.h"

#include "Windows/AllowWindowsPlatformTypes.h"
#include <d3d12.h>
#include <dxgi1_4.h>
#include "Windows/HideWindowsPlatformTypes.h"

using Microsoft::WRL::ComPtr;


FSpoutNativeDevice& FSpoutNativeDevice::Get()
{
	static FSpoutNativeDevice Instance;
	return Instance;
}

bool FSpoutNativeDevice::EnsureCreated(FString& OutWhy)
{
	FSpoutScopeLock Lock(&InitMutex);
	if (bDisabled.load())
	{
		OutWhy = DisabledWhy;
		return false;
	}
	if (Device && Context)
	{
		return true;
	}
	TRACE_CPUPROFILER_EVENT_SCOPE(Spout_NativeDeviceCreate);
	auto Refuse = [this, &OutWhy](const FString& Why)
	{
		DisabledWhy = Why;
		OutWhy = Why;
		bDisabled = true;
		return false;
	};
	if (!GDynamicRHI || GDynamicRHI->GetInterfaceType() != ERHIInterfaceType::D3D12)
	{
		return Refuse(TEXT("the RHI is not D3D12"));
	}
	ID3D12Device* Device12 = static_cast<ID3D12Device*>(GDynamicRHI->RHIGetNativeDevice());
	if (!Device12)
	{
		return Refuse(TEXT("Unreal's D3D12 device is not available"));
	}
	const LUID Wanted = Device12->GetAdapterLuid();
	ComPtr<IDXGIFactory4> Factory;
	HRESULT Result = CreateDXGIFactory1(IID_PPV_ARGS(Factory.GetAddressOf()));
	if (FAILED(Result))
	{
		return Refuse(FString::Printf(TEXT("the DXGI factory could not be created (hr=0x%08x)"), static_cast<uint32>(Result)));
	}
	ComPtr<IDXGIAdapter1> Adapter;
	Result = Factory->EnumAdapterByLuid(Wanted, IID_PPV_ARGS(Adapter.GetAddressOf()));
	if (FAILED(Result) || !Adapter)
	{
		return Refuse(FString::Printf(TEXT("the adapter Unreal renders with was not found (hr=0x%08x)"), static_cast<uint32>(Result)));
	}
	const D3D_FEATURE_LEVEL FeatureLevels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
	ComPtr<ID3D11Device> BaseDevice;
	ComPtr<ID3D11DeviceContext> BaseContext;
	// With Unreal's debug layer on, this device is a debug device as well, so both sides of the
	// slots and fences are checked. Without the SDK layers installed it is made as usual.
	bool bDebugLayer = GRHIGlobals.IsDebugLayerEnabled;
	Result = D3D11CreateDevice(Adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT | (bDebugLayer ? D3D11_CREATE_DEVICE_DEBUG : 0),
		FeatureLevels, 2, D3D11_SDK_VERSION, BaseDevice.GetAddressOf(), nullptr, BaseContext.GetAddressOf());
	if (FAILED(Result) && bDebugLayer)
	{
		UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout native device: the device could not be made with the D3D11 debug layer (hr=0x%08x); made without it."), static_cast<uint32>(Result));
		bDebugLayer = false;
		Result = D3D11CreateDevice(Adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, FeatureLevels, 2, D3D11_SDK_VERSION,
			BaseDevice.GetAddressOf(), nullptr, BaseContext.GetAddressOf());
	}
	if (FAILED(Result) || !BaseDevice || !BaseContext)
	{
		return Refuse(FString::Printf(TEXT("the native D3D11 device could not be created (hr=0x%08x)"), static_cast<uint32>(Result)));
	}
	// The adapter of the device that was actually made, compared again: a mismatch is refused.
	ComPtr<IDXGIDevice> DxgiDevice;
	ComPtr<IDXGIAdapter> MadeOn;
	DXGI_ADAPTER_DESC MadeDesc = {};
	if (FAILED(BaseDevice.As(&DxgiDevice)) || FAILED(DxgiDevice->GetAdapter(MadeOn.GetAddressOf())) || FAILED(MadeOn->GetDesc(&MadeDesc))
		|| MadeDesc.AdapterLuid.LowPart != Wanted.LowPart || MadeDesc.AdapterLuid.HighPart != Wanted.HighPart)
	{
		return Refuse(TEXT("the native device is not on the adapter Unreal renders with"));
	}
	ComPtr<ID3D11Device5> Device5;
	ComPtr<ID3D11DeviceContext4> Context4;
	if (FAILED(BaseDevice.As(&Device5)) || FAILED(BaseContext.As(&Context4)))
	{
		return Refuse(TEXT("the D3D11 device has no shared fences (ID3D11Device5 and ID3D11DeviceContext4 are needed)"));
	}
	// A diagnostic, off by default: with 0 the device's GPU scheduling priority is left alone.
	const int32 GpuPriority = SpoutLimits::AsyncReceiveGpuPriority();
	if (GpuPriority != 0)
	{
		const HRESULT PriorityResult = DxgiDevice->SetGPUThreadPriority(GpuPriority);
		UE_LOG(LogSpoutPlugin, Log, TEXT("Spout native device: GPU priority %d asked for (hr=0x%08x)."),
			GpuPriority, static_cast<uint32>(PriorityResult));
	}
	// The priority in force is read back from the device in every case, asked for or not, so that
	// the log records what the device actually runs with.
	int GpuPriorityNow = 0;
	const HRESULT PriorityReadResult = DxgiDevice->GetGPUThreadPriority(&GpuPriorityNow);
	const FString EffectivePriority = SUCCEEDED(PriorityReadResult) ? FString::Printf(TEXT("%d"), static_cast<int32>(GpuPriorityNow)) : FString(TEXT("unreadable"));
	if (bDebugLayer && SUCCEEDED(BaseDevice.As(&InfoQueue)) && InfoQueue)
	{
		// Corruption, errors and warnings are kept. Informational messages (every object made or
		// released produces one) are not.
		D3D11_MESSAGE_SEVERITY Denied[] = { D3D11_MESSAGE_SEVERITY_INFO, D3D11_MESSAGE_SEVERITY_MESSAGE };
		D3D11_INFO_QUEUE_FILTER Filter = {};
		Filter.DenyList.NumSeverities = 2;
		Filter.DenyList.pSeverityList = Denied;
		// This queue belongs to the new device. Replace its default filter rather than
		// append to it (the SDK layer can already deny INFO). Do not clear messages.
		InfoQueue->ClearStorageFilter();
		InfoQueue->ClearRetrievalFilter();
		const HRESULT FilterResult = InfoQueue->AddStorageFilterEntries(&Filter);
		if (FAILED(FilterResult))
		{
			InfoQueue.Reset();
			return Refuse(FString::Printf(TEXT("the native device's debug filter could not be configured (hr=0x%08x)"), static_cast<uint32>(FilterResult)));
		}
	}
	DebugLayerMessages = 0;
	Device = MoveTemp(Device5);
	Context = MoveTemp(Context4);
	UE_LOG(LogSpoutPlugin, Log, TEXT("Spout native device: created on '%s' (D3D11 debug layer %s, GPU priority setting %d, effective %s)."),
		MadeDesc.Description, InfoQueue ? TEXT("on") : TEXT("off"), GpuPriority, *EffectivePriority);
	return true;
}

void FSpoutNativeDevice::ReportDebugLayer()
{
	FSpoutScopeLock Lock(&InitMutex);
	ReportDebugLayerLocked();
}

void FSpoutNativeDevice::ReportDebugLayerLocked()
{
	if (!InfoQueue)
	{
		return;
	}
	const uint64 Stored = InfoQueue->GetNumStoredMessages();
	for (uint64 I = 0; I < Stored; ++I)
	{
		SIZE_T Length = 0;
		if (FAILED(InfoQueue->GetMessage(I, nullptr, &Length)) || Length < sizeof(D3D11_MESSAGE))
		{
			continue;
		}
		TArray<uint8> Buffer;
		Buffer.SetNumZeroed(static_cast<int32>(Length));
		D3D11_MESSAGE* Message = reinterpret_cast<D3D11_MESSAGE*>(Buffer.GetData());
		if (SUCCEEDED(InfoQueue->GetMessage(I, Message, &Length)) && Message->Severity <= D3D11_MESSAGE_SEVERITY_WARNING)
		{
			++DebugLayerMessages;
			UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout native device: D3D11 debug layer message (severity %d, id %d): %s"),
				static_cast<int32>(Message->Severity), static_cast<int32>(Message->ID), ANSI_TO_TCHAR(Message->pDescription));
		}
	}
	InfoQueue->ClearStoredMessages();
}

void FSpoutNativeDevice::Shutdown()
{
	FSpoutScopeLock Lock(&InitMutex);
	{
		FSpoutScopeLock ContextLock(&ContextMutex);
		if (Context)
		{
			Context->ClearState();
			Context->Flush();
		}
		Context.Reset();
	}
	if (InfoQueue)
	{
		ReportDebugLayerLocked();
		UE_LOG(LogSpoutPlugin, Log, TEXT("Spout native device: its D3D11 debug layer reported %lld messages in this process (corruption, errors and warnings; %llu more were dropped by its storage limit)."),
			DebugLayerMessages, static_cast<uint64>(InfoQueue->GetNumMessagesDiscardedByMessageCountLimit()));
		InfoQueue.Reset();
	}
	Device.Reset();
	bDisabled = false;
	DisabledWhy.Reset();
}

void FSpoutNativeDevice::Disable(const TCHAR* Why, HRESULT Result)
{
	FSpoutScopeLock Lock(&InitMutex);
	if (bDisabled.load())
	{
		return;
	}
	DisabledWhy = FString::Printf(TEXT("%s (hr=0x%08x)"), Why, static_cast<uint32>(Result));
	bDisabled = true;
	UE_LOG(LogSpoutPlugin, Warning, TEXT("Spout: Async Receive is off for this process: %s. Streams use the synchronous receive."), *DisabledWhy);
}

#if SPOUT_WITH_TESTS
void FSpoutNativeDevice::ReenableForTest()
{
	FSpoutScopeLock Lock(&InitMutex);
	if (Device && Device->GetDeviceRemovedReason() == S_OK)
	{
		bDisabled = false;
		DisabledWhy.Reset();
	}
}
#endif

#endif // PLATFORM_WINDOWS
