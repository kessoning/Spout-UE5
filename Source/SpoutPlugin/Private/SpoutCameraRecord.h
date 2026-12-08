// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * The camera record a camera sender publishes as its frame data.
 *
 * The record is a single-line JSON object so that any Spout application reading the sender's memory buffer can parse
 * it without this plugin:
 *
 *   {"type":"spout-camera","version":1,"frame":1234,"time":12.5,"timecode":"00:00:12:15","timecodeRate":[30,1],
 *    "location":[0,0,100],"rotation":[0,90,0],"fov":90,"projection":"perspective","orthoWidth":512,
 *    "width":1920,"height":1080}
 *
 * Units are Unreal's: centimetres, degrees, left-handed with Z up; rotation is [pitch, yaw, roll]. "timecode" and
 * "timecodeRate" are present only when the engine has a timecode. Readers must ignore keys they do not know, so later
 * versions can add fields without breaking them.
 */

#pragma once

#include "CoreMinimal.h"
#include "SpoutCameraData.h"

struct FMinimalViewInfo;
class UWorld;

namespace SpoutCameraRecord
{
	/** The value of the record's "type" key. */
	extern const TCHAR* const RecordType;

	/** The record for View rendered at Size pixels in World, stamped with the current engine frame, time and timecode. */
	FSpoutCameraData Make(const FMinimalViewInfo& View, FIntPoint Size, const UWorld* World);

	/** Writes Data as the record described above. Values that are not finite are written as 0. */
	FString ToJson(const FSpoutCameraData& Data);

	/**
	 * Reads a record written by ToJson. Returns false, leaving OutData unchanged, when Text is not a JSON object whose
	 * "type" is RecordType; missing keys keep their defaults.
	 */
	bool FromJson(const FString& Text, FSpoutCameraData& OutData);
}
