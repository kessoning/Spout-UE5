// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

/**
 * Declares the per-frame data buffer that travels beside a Spout texture.
 *
 * The layout is the Spout SDK's shared memory buffer (WriteMemoryBuffer / ReadMemoryBuffer), so
 * data written here can be read by any Spout application that uses those calls, and the reverse:
 *
 *   - a named file mapping "<sender name>_map", guarded by the named mutex "<sender name>_map_mutex";
 *   - bytes 0..15 hold the payload capacity as decimal ASCII digits, null-terminated;
 *   - the payload starts at byte 16 and is null-terminated, so the mapping is capacity + 32 bytes.
 *
 * The bundled Spout.dll only exports these calls on its OpenGL classes, which the plugin does not
 * use, so the format is implemented here with plain Win32 calls.
 *
 * Every lock is a bounded wait. A writer that cannot get the mutex keeps its text and tries again
 * with the next frame; a reader that cannot get it keeps the last text it read. Neither ever
 * blocks a render or worker thread for more than the timeout it is given.
 *
 * Neither class is internally synchronised; each instance belongs to one thread at a time.
 */
#pragma once

#include "CoreMinimal.h"

namespace SpoutFrameData
{
	/** Bytes reserved before the payload for the ASCII capacity header. */
	constexpr int32 HeaderBytes = 16;

	/** Extra bytes the SDK adds to every mapping: the header plus room for a terminator. */
	constexpr int32 MappingOverheadBytes = 32;

	/** Capacity limits accepted by the sender property. */
	constexpr int32 MinCapacityBytes = 64;
	constexpr int32 DefaultCapacityBytes = 4096;
	constexpr int32 MaxCapacityBytes = 1024 * 1024;

	/** Builds "<Utf8SenderName><Suffix>" with a terminator. Returns false for an empty name or a name too long for the SDK's 256-byte buffers. */
	bool MakeName(const ANSICHAR* Utf8SenderName, const ANSICHAR* Suffix, TArray<ANSICHAR>& OutName);

	/**
	 * Parses the capacity header the SDK writes with _itoa_s. Returns -1 when the header holds no
	 * digits or a value outside 0..MaxValue.
	 */
	int32 ParseCapacityHeader(const ANSICHAR* Header, int32 MaxValue);

	/** Result of a write attempt. */
	enum class EWriteResult : uint8
	{
		Written,
		/** The mutex was busy for the whole timeout. Nothing was written; try again later. */
		Busy,
		/** The payload does not fit the buffer's capacity. Nothing was written. */
		TooLarge,
		/** The buffer is not open. */
		NotOpen
	};
}

/** Sender side: owns (or joins) the "<sender>_map" buffer and writes text into it. */
class FSpoutFrameDataWriter
{
public:
	FSpoutFrameDataWriter() = default;
	~FSpoutFrameDataWriter();
	FSpoutFrameDataWriter(const FSpoutFrameDataWriter&) = delete;
	FSpoutFrameDataWriter& operator=(const FSpoutFrameDataWriter&) = delete;

	/**
	 * Creates the buffer for a sender with room for CapacityBytes of payload. If a mapping with that
	 * name already exists (an earlier run that did not clean up, or an SDK receiver that asked for
	 * data before this sender started), it is reused and the capacity is limited to what that
	 * mapping can hold. Closes any previously open buffer first.
	 */
	bool Open(const ANSICHAR* Utf8SenderName, int32 CapacityBytes, uint32 LockTimeoutMilliseconds);
	void Close();
	bool IsOpen() const { return View != nullptr; }

	/** Payload capacity in bytes, excluding the terminator. Zero when closed. */
	int32 GetCapacity() const { return Capacity; }

	/** Writes Size bytes and a terminator. Size may be zero, which clears the data. */
	SpoutFrameData::EWriteResult Write(const ANSICHAR* Data, int32 Size, uint32 LockTimeoutMilliseconds);

private:
	void* Mapping = nullptr;
	void* Mutex = nullptr;
	uint8* View = nullptr;
	int32 Capacity = 0;
};

/** Receiver side: opens a sender's "<sender>_map" buffer, if there is one, and reads its text. */
class FSpoutFrameDataReader
{
public:
	FSpoutFrameDataReader() = default;
	~FSpoutFrameDataReader();
	FSpoutFrameDataReader(const FSpoutFrameDataReader&) = delete;
	FSpoutFrameDataReader& operator=(const FSpoutFrameDataReader&) = delete;

	/**
	 * Opens an existing buffer read-only. Never creates one: a missing buffer simply means the
	 * sender publishes no data. Closes any previously open buffer first.
	 */
	bool TryOpen(const ANSICHAR* Utf8SenderName);
	void Close();
	bool IsOpen() const { return View != nullptr; }

	/**
	 * Copies the current payload, up to its terminator, into OutData (without a terminator).
	 * Returns false, leaving OutData untouched, when the buffer is closed, the mutex stayed busy for
	 * the whole timeout, or the header is not a valid capacity for this mapping.
	 */
	bool Read(TArray<ANSICHAR>& OutData, uint32 LockTimeoutMilliseconds);

private:
	void* Mapping = nullptr;
	void* Mutex = nullptr;
	const uint8* View = nullptr;
	int32 ViewBytes = 0;
};
