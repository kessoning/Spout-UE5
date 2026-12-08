// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutCameraRecord.h"

#include "Camera/CameraTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/World.h"
#include "Misc/App.h"
#include "Misc/QualifiedFrameTime.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	double Finite(double Value)
	{
		return FMath::IsFinite(Value) ? Value : 0.0;
	}

	bool ReadNumbers(const FJsonObject& Object, const TCHAR* Field, double* Out, int32 Count)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Object.TryGetArrayField(Field, Values) || !Values || Values->Num() != Count)
		{
			return false;
		}
		double Read[3] = {};
		check(Count <= UE_ARRAY_COUNT(Read));
		for (int32 Index = 0; Index < Count; ++Index)
		{
			if (!(*Values)[Index].IsValid() || !(*Values)[Index]->TryGetNumber(Read[Index]))
			{
				return false;
			}
		}
		FMemory::Memcpy(Out, Read, sizeof(double) * Count);
		return true;
	}
}

namespace SpoutCameraRecord
{
	const TCHAR* const RecordType = TEXT("spout-camera");

	FSpoutCameraData Make(const FMinimalViewInfo& View, FIntPoint Size, const UWorld* World)
	{
		FSpoutCameraData Data;
		Data.Frame = static_cast<int64>(GFrameCounter);
		Data.Time = World ? World->GetTimeSeconds() : 0.0;
		const TOptional<FQualifiedFrameTime> FrameTime = FApp::GetCurrentFrameTime();
		if (FrameTime.IsSet())
		{
			Data.Timecode = FrameTime->ToTimecode().ToString();
			Data.TimecodeRate = FrameTime->Rate;
		}
		Data.Location = View.Location;
		Data.Rotation = View.Rotation;
		Data.FieldOfView = View.FOV;
		Data.bOrthographic = View.ProjectionMode == ECameraProjectionMode::Orthographic;
		Data.OrthoWidth = View.OrthoWidth;
		Data.Width = Size.X;
		Data.Height = Size.Y;
		return Data;
	}

	FString ToJson(const FSpoutCameraData& Data)
	{
		TStringBuilder<512> Json;
		Json.Appendf(TEXT("{\"type\":\"%s\",\"version\":1,\"frame\":%lld,\"time\":%.9g"),
			RecordType, static_cast<long long>(Data.Frame), Finite(Data.Time));
		// The timecode is built from digits and separators only, so it needs no escaping.
		if (!Data.Timecode.IsEmpty() && Data.TimecodeRate.Numerator > 0 && Data.TimecodeRate.Denominator > 0)
		{
			Json.Appendf(TEXT(",\"timecode\":\"%s\",\"timecodeRate\":[%d,%d]"),
				*Data.Timecode, Data.TimecodeRate.Numerator, Data.TimecodeRate.Denominator);
		}
		// Nine significant digits keep a location 100 km from the origin exact to a millimetre, without the 17-digit
		// tails that printing a double in full produces.
		Json.Appendf(TEXT(",\"location\":[%.9g,%.9g,%.9g],\"rotation\":[%.9g,%.9g,%.9g]"),
			Finite(Data.Location.X), Finite(Data.Location.Y), Finite(Data.Location.Z),
			Finite(Data.Rotation.Pitch), Finite(Data.Rotation.Yaw), Finite(Data.Rotation.Roll));
		Json.Appendf(TEXT(",\"fov\":%.9g,\"projection\":\"%s\",\"orthoWidth\":%.9g,\"width\":%d,\"height\":%d}"),
			Finite(Data.FieldOfView), Data.bOrthographic ? TEXT("orthographic") : TEXT("perspective"),
			Finite(Data.OrthoWidth), Data.Width, Data.Height);
		return FString(Json.ToView());
	}

	bool FromJson(const FString& Text, FSpoutCameraData& OutData)
	{
		TSharedPtr<FJsonObject> Object;
		const TSharedRef<TJsonReader<TCHAR>> Reader = TJsonReaderFactory<TCHAR>::Create(Text);
		if (!FJsonSerializer::Deserialize(Reader, Object) || !Object.IsValid())
		{
			return false;
		}
		FString Type;
		if (!Object->TryGetStringField(TEXT("type"), Type) || Type != RecordType)
		{
			return false;
		}

		FSpoutCameraData Data;
		double Number = 0.0;
		if (Object->TryGetNumberField(TEXT("frame"), Number))
		{
			Data.Frame = static_cast<int64>(Number);
		}
		Object->TryGetNumberField(TEXT("time"), Data.Time);
		double Rate[2] = {};
		if (Object->TryGetStringField(TEXT("timecode"), Data.Timecode) && ReadNumbers(*Object, TEXT("timecodeRate"), Rate, 2))
		{
			Data.TimecodeRate = FFrameRate(static_cast<uint32>(FMath::Max(Rate[0], 0.0)), static_cast<uint32>(FMath::Max(Rate[1], 1.0)));
		}
		else
		{
			Data.Timecode.Reset();
		}
		double Vector[3] = {};
		if (ReadNumbers(*Object, TEXT("location"), Vector, 3))
		{
			Data.Location = FVector(Vector[0], Vector[1], Vector[2]);
		}
		if (ReadNumbers(*Object, TEXT("rotation"), Vector, 3))
		{
			Data.Rotation = FRotator(Vector[0], Vector[1], Vector[2]);
		}
		if (Object->TryGetNumberField(TEXT("fov"), Number))
		{
			Data.FieldOfView = static_cast<float>(Number);
		}
		FString Projection;
		if (Object->TryGetStringField(TEXT("projection"), Projection))
		{
			Data.bOrthographic = Projection == TEXT("orthographic");
		}
		if (Object->TryGetNumberField(TEXT("orthoWidth"), Number))
		{
			Data.OrthoWidth = static_cast<float>(Number);
		}
		Object->TryGetNumberField(TEXT("width"), Data.Width);
		Object->TryGetNumberField(TEXT("height"), Data.Height);
		OutData = MoveTemp(Data);
		return true;
	}
}
