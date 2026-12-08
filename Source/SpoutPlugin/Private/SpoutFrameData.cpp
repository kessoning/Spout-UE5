// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutFrameData.h"

#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#include "Windows/WindowsHWrapper.h"
#include "Windows/HideWindowsPlatformTypes.h"
#include <cstring>

namespace
{
	// The SDK builds these names in 256-byte buffers; a longer name could never match its objects.
	constexpr int32 SdkNameBytes = 256;
	constexpr char MapSuffix[] = "_map";
	constexpr char MutexSuffix[] = "_map_mutex";

	/** Size of the mapped view, rounded up to whole pages, or 0 when it cannot be queried. */
	int32 QueryViewBytes(const void* View)
	{
		MEMORY_BASIC_INFORMATION Info;
		if (!View || ::VirtualQuery(View, &Info, sizeof(Info)) != sizeof(Info))
		{
			return 0;
		}
		return static_cast<int32>(FMath::Min<SIZE_T>(Info.RegionSize, MAX_int32));
	}

	/** Owns one wait on a named mutex. An abandoned mutex is owned too, and reported separately. */
	class FMutexLock
	{
	public:
		FMutexLock(void* InMutex, uint32 TimeoutMilliseconds)
			: Mutex(InMutex)
		{
			const DWORD Result = ::WaitForSingleObject(static_cast<HANDLE>(Mutex), TimeoutMilliseconds);
			bOwned = Result == WAIT_OBJECT_0 || Result == WAIT_ABANDONED;
			bAbandoned = Result == WAIT_ABANDONED;
		}
		~FMutexLock()
		{
			if (bOwned)
			{
				::ReleaseMutex(static_cast<HANDLE>(Mutex));
			}
		}
		FMutexLock(const FMutexLock&) = delete;
		FMutexLock& operator=(const FMutexLock&) = delete;

		bool IsOwned() const { return bOwned; }
		bool WasAbandoned() const { return bAbandoned; }

	private:
		void* Mutex;
		bool bOwned = false;
		bool bAbandoned = false;
	};

	void WriteCapacityHeader(uint8* View, int32 Capacity)
	{
		ANSICHAR Digits[SpoutFrameData::HeaderBytes] = {};
		FCStringAnsi::Snprintf(Digits, UE_ARRAY_COUNT(Digits), "%d", Capacity);
		std::memcpy(View, Digits, SpoutFrameData::HeaderBytes);
	}
}

bool SpoutFrameData::MakeName(const ANSICHAR* Utf8SenderName, const ANSICHAR* Suffix, TArray<ANSICHAR>& OutName)
{
	OutName.Reset();
	if (!Utf8SenderName || !Utf8SenderName[0] || !Suffix)
	{
		return false;
	}
	const int32 NameBytes = static_cast<int32>(std::strlen(Utf8SenderName));
	const int32 SuffixBytes = static_cast<int32>(std::strlen(Suffix));
	const int32 Total = NameBytes + SuffixBytes + 1;
	if (Total > SdkNameBytes)
	{
		return false;
	}
	OutName.SetNumUninitialized(Total);
	std::memcpy(OutName.GetData(), Utf8SenderName, NameBytes);
	std::memcpy(OutName.GetData() + NameBytes, Suffix, SuffixBytes + 1);
	return true;
}

int32 SpoutFrameData::ParseCapacityHeader(const ANSICHAR* Header, int32 MaxValue)
{
	if (!Header)
	{
		return -1;
	}
	int64 Value = 0;
	int32 Digits = 0;
	// The SDK writes the digits with _itoa_s and a terminator inside the first 16 bytes; a reader
	// treats byte 15 as the end whatever it holds.
	for (int32 Index = 0; Index < HeaderBytes - 1 && Header[Index] != '\0'; ++Index)
	{
		const ANSICHAR Char = Header[Index];
		if (Char < '0' || Char > '9')
		{
			return -1;
		}
		Value = Value * 10 + (Char - '0');
		if (Value > MaxValue)
		{
			return -1;
		}
		++Digits;
	}
	return Digits > 0 ? static_cast<int32>(Value) : -1;
}

FSpoutFrameDataWriter::~FSpoutFrameDataWriter()
{
	Close();
}

bool FSpoutFrameDataWriter::Open(const ANSICHAR* Utf8SenderName, int32 CapacityBytes, uint32 LockTimeoutMilliseconds)
{
	using namespace SpoutFrameData;
	Close();

	TArray<ANSICHAR> MapName;
	TArray<ANSICHAR> MutexName;
	if (!MakeName(Utf8SenderName, MapSuffix, MapName) || !MakeName(Utf8SenderName, MutexSuffix, MutexName))
	{
		return false;
	}
	const int32 Requested = FMath::Clamp(CapacityBytes, MinCapacityBytes, MaxCapacityBytes);

	Mutex = ::CreateMutexA(nullptr, /*bInitialOwner*/ 0, MutexName.GetData());
	if (!Mutex)
	{
		return false;
	}
	Mapping = ::CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
		static_cast<DWORD>(Requested + MappingOverheadBytes), MapName.GetData());
	const bool bExisted = Mapping && ::GetLastError() == ERROR_ALREADY_EXISTS;
	if (!Mapping)
	{
		Close();
		return false;
	}
	View = static_cast<uint8*>(::MapViewOfFile(static_cast<HANDLE>(Mapping), FILE_MAP_ALL_ACCESS, 0, 0, 0));
	const int32 ViewBytes = QueryViewBytes(View);
	if (!View || ViewBytes < HeaderBytes + MinCapacityBytes + 1)
	{
		Close();
		return false;
	}

	FMutexLock Lock(Mutex, LockTimeoutMilliseconds);
	if (!Lock.IsOwned())
	{
		Close();
		return false;
	}
	// A mapping that already existed keeps its size. When it carries a valid header (an SDK sender
	// of the same name, or an earlier run of this one), that capacity is what its readers expect,
	// so it is kept. Without one (an SDK receiver can create the mapping before any sender exists)
	// the header is written for the space the view actually has.
	const int32 RoomInView = ViewBytes - MappingOverheadBytes;
	const int32 Existing = bExisted ? ParseCapacityHeader(reinterpret_cast<const ANSICHAR*>(View), RoomInView) : -1;
	if (Existing > 0)
	{
		Capacity = FMath::Min(Requested, Existing);
	}
	else
	{
		Capacity = FMath::Min(Requested, RoomInView);
		WriteCapacityHeader(View, Capacity);
	}
	View[HeaderBytes] = 0;
	return true;
}

void FSpoutFrameDataWriter::Close()
{
	if (View)
	{
		::UnmapViewOfFile(View);
		View = nullptr;
	}
	if (Mapping)
	{
		::CloseHandle(static_cast<HANDLE>(Mapping));
		Mapping = nullptr;
	}
	if (Mutex)
	{
		::CloseHandle(static_cast<HANDLE>(Mutex));
		Mutex = nullptr;
	}
	Capacity = 0;
}

SpoutFrameData::EWriteResult FSpoutFrameDataWriter::Write(const ANSICHAR* Data, int32 Size, uint32 LockTimeoutMilliseconds)
{
	using namespace SpoutFrameData;
	if (!View)
	{
		return EWriteResult::NotOpen;
	}
	if (Size < 0 || Size > Capacity || (Size > 0 && !Data))
	{
		return EWriteResult::TooLarge;
	}
	FMutexLock Lock(Mutex, LockTimeoutMilliseconds);
	if (!Lock.IsOwned())
	{
		return EWriteResult::Busy;
	}
	// An abandoned mutex means a peer died while holding it; the whole payload is rewritten here,
	// so nothing it left half-written survives.
	if (Size > 0)
	{
		std::memcpy(View + HeaderBytes, Data, Size);
	}
	View[HeaderBytes + Size] = 0;
	return EWriteResult::Written;
}

FSpoutFrameDataReader::~FSpoutFrameDataReader()
{
	Close();
}

bool FSpoutFrameDataReader::TryOpen(const ANSICHAR* Utf8SenderName)
{
	using namespace SpoutFrameData;
	Close();

	TArray<ANSICHAR> MapName;
	TArray<ANSICHAR> MutexName;
	if (!MakeName(Utf8SenderName, MapSuffix, MapName) || !MakeName(Utf8SenderName, MutexSuffix, MutexName))
	{
		return false;
	}
	Mapping = ::OpenFileMappingA(FILE_MAP_READ, /*bInheritHandle*/ 0, MapName.GetData());
	if (!Mapping)
	{
		return false;
	}
	// Every SDK writer creates the mutex with the mapping. Reading without it could return a
	// payload torn by a concurrent write, so a mapping without its mutex is not used.
	Mutex = ::OpenMutexA(SYNCHRONIZE | MUTEX_MODIFY_STATE, /*bInheritHandle*/ 0, MutexName.GetData());
	View = Mutex ? static_cast<const uint8*>(::MapViewOfFile(static_cast<HANDLE>(Mapping), FILE_MAP_READ, 0, 0, 0)) : nullptr;
	ViewBytes = QueryViewBytes(View);
	if (!View || ViewBytes <= HeaderBytes)
	{
		Close();
		return false;
	}
	return true;
}

void FSpoutFrameDataReader::Close()
{
	if (View)
	{
		::UnmapViewOfFile(View);
		View = nullptr;
	}
	if (Mapping)
	{
		::CloseHandle(static_cast<HANDLE>(Mapping));
		Mapping = nullptr;
	}
	if (Mutex)
	{
		::CloseHandle(static_cast<HANDLE>(Mutex));
		Mutex = nullptr;
	}
	ViewBytes = 0;
}

bool FSpoutFrameDataReader::Read(TArray<ANSICHAR>& OutData, uint32 LockTimeoutMilliseconds)
{
	using namespace SpoutFrameData;
	if (!View)
	{
		return false;
	}
	FMutexLock Lock(Mutex, LockTimeoutMilliseconds);
	// A mutex abandoned by a writer that died mid-write guards a payload that may be torn; the
	// last good text is kept instead.
	if (!Lock.IsOwned() || Lock.WasAbandoned())
	{
		return false;
	}
	const int32 Capacity = ParseCapacityHeader(reinterpret_cast<const ANSICHAR*>(View), ViewBytes - HeaderBytes);
	if (Capacity < 0)
	{
		return false;
	}
	const ANSICHAR* Payload = reinterpret_cast<const ANSICHAR*>(View + HeaderBytes);
	int32 Length = 0;
	while (Length < Capacity && Payload[Length] != '\0')
	{
		++Length;
	}
	// Reset keeps the allocation, so a steady stream of similar payloads does not reallocate.
	OutData.Reset(Length);
	OutData.Append(Payload, Length);
	return true;
}

#endif // PLATFORM_WINDOWS
