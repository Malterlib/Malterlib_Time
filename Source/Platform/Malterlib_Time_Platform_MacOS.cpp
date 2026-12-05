// Copyright © Unbroken AB
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

#include <Mib/Core/Core>
#include <Mib/Core/PlatformSpecific/PosixErrNo>

#include "../Malterlib_Time_Platform.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <sys/time.h>
#include <sys/sysctl.h>
#include <mach/mach_time.h>

void NMib::NTime::NPlatform::fg_TimeRaw_GetUTCOffset(NTime::CTimeSpan *_pTimeOffset)
{
#if 1
	time_t RawTime;
	time(&RawTime);
	tm ResultBuffer;
	tm *pTime = localtime_r(&RawTime, &ResultBuffer);
	if (!pTime)
	{
		int ErrNo = errno;
		DMibError(NMib::NPlatform::fg_FormatErrno("localtime_r (get utf offset)", ErrNo));
	}

	*_pTimeOffset = NTime::CTimeSpanConvert::fs_CreateSecondSpan(pTime->tm_gmtoff);
#else
	CFTimeZoneRef TimeZone = CFTimeZoneCopySystem();
	CFAbsoluteTime Now = CFAbsoluteTimeGetCurrent();
	int64 Diff = int64(CFTimeZoneGetSecondsFromGMT(TimeZone, Now));

	*_pTimeOffset = NTime::CTimeSpanConvert::fs_CreateSecondSpan(Diff);
#endif
}

NMib::NTime::CTime NMib::NTime::NPlatform::fg_TimeRaw_ToLocal(CTime const &_Time)
{
	if (_Time.f_GetSeconds() < NTime::NPrivate::CConst::mc_UnixEpochSeconds)
		return _Time;

	auto UnixSeconds = CTimeConvert(_Time).f_UnixSeconds();
	if (UnixSeconds > uint64(TCLimitsInt<time_t>::mc_Max))
		return _Time;

	time_t RawTime = UnixSeconds;

	tm ResultBuffer;
	tm *pTime = localtime_r(&RawTime, &ResultBuffer);

	if (!pTime)
	{
		int ErrNo = errno;
		DMibError(NMib::NPlatform::fg_FormatErrno("localtime_r (get utf offset)", ErrNo));
	}

	return CTimeConvert::fs_CreateTimeIntFrac(1900 + pTime->tm_year, pTime->tm_mon + 1, pTime->tm_mday, pTime->tm_hour, pTime->tm_min, pTime->tm_sec, _Time.f_GetFractionInt());
}

NMib::NTime::CTime NMib::NTime::NPlatform::fg_TimeRaw_ToUtc(CTime const &_Time)
{
	if (_Time.f_GetSeconds() < NTime::NPrivate::CConst::mc_UnixEpochSeconds)
		return _Time;

	auto UnixSeconds = CTimeConvert(_Time).f_UnixSeconds();
	if (UnixSeconds > uint64(TCLimitsInt<time_t>::mc_Max))
		return _Time;

	time_t RawTime = UnixSeconds;

	tm ResultBuffer;
	tm *pTime = localtime_r(&RawTime, &ResultBuffer);

	if (!pTime)
	{
		int ErrNo = errno;
		DMibError(NMib::NPlatform::fg_FormatErrno("localtime_r (get utf offset)", ErrNo));
	}

	CTime Return = _Time - NTime::CTimeSpanConvert::fs_CreateSecondSpan(pTime->tm_gmtoff);
	if (Return.f_GetSeconds() < NTime::NPrivate::CConst::mc_UnixEpochSeconds)
		return _Time;

	UnixSeconds = CTimeConvert(Return).f_UnixSeconds();
	if (UnixSeconds > uint64(TCLimitsInt<time_t>::mc_Max))
		return _Time;

	auto LastOffset = pTime->tm_gmtoff;

	RawTime = UnixSeconds;
	pTime = localtime_r(&RawTime, &ResultBuffer);
	if (!pTime)
	{
		int ErrNo = errno;
		DMibError(NMib::NPlatform::fg_FormatErrno("localtime_r (get utf offset)", ErrNo));
	}

	if (pTime->tm_gmtoff != LastOffset)
		Return += NTime::CTimeSpanConvert::fs_CreateSecondSpan(LastOffset - pTime->tm_gmtoff);

	return Return;
}

void NMib::NTime::NPlatform::fg_TimeRaw_GetNow(NMib::NTime::CTime *_pTime)
{
	timeval Time;
	gettimeofday(&Time, nullptr);
	int64 Seconds = Time.tv_sec;
	fp64 Fraction = fp64(Time.tv_usec) / fp64(1000000);
	*_pTime = CTimeConvert::fs_FromUnixSeconds(Seconds);
	_pTime->f_SetFraction(Fraction);
}

fp64 NMib::NTime::NPlatform::fg_TimeRaw_Resolution()
{
	return fg_Max(fp64(1.0 / 1000000.0), fg_TimerRaw_PreciseResolution());
}

int64 NMib::NTime::NPlatform::fg_TimerRaw_PreciseGet()
{
	return mach_absolute_time();
}

fp64 NMib::NTime::NPlatform::fg_TimerRaw_PreciseResolution()
{
	return fp64(1.0) / fp64(fg_TimerRaw_SafeFrequency());
}

fp64 NMib::NTime::NPlatform::fg_TimerRaw_SafeResolution()
{
	return fp64(1.0) / fp64(fg_TimerRaw_SafeFrequency());
}

int64 NMib::NTime::NPlatform::fg_TimerRaw_SafeFrequency()
{
	return fg_TimerRaw_PreciseFrequency();
}

int64 NMib::NTime::NPlatform::fg_TimerRaw_SafeGet()
{
	return mach_absolute_time();
}

int64 NMib::NTime::NPlatform::fg_TimerRaw_PreciseFrequency()
{
	mach_timebase_info_data_t TimeBase = {0};
	mach_timebase_info(&TimeBase);
	return (1000000000LL * TimeBase.denom) / TimeBase.numer;
}

namespace NMib::NTime::NPlatform
{
	namespace
	{
		// DVFS tables store (frequency, voltage) pairs. The frequency unit (Hz or kHz) varies by chip and table.
		// Interpret values below 10,000,000 as kHz.
		uint64 fg_PowerManagerTableMaxFrequency(io_registry_entry_t _Entry, ch8 const *_pProperty)
		{
			io_struct_inband_t Buffer;
			uint32_t Size = sizeof(Buffer);
			if (IORegistryEntryGetProperty(_Entry, _pProperty, Buffer, &Size) != KERN_SUCCESS)
				return 0;

			uint64 MaxFrequency = 0;
			for (uint32_t iOffset = 0; iOffset + 2 * sizeof(uint32) <= Size; iOffset += 2 * sizeof(uint32))
			{
				uint32 RawFrequency;
				memcpy(&RawFrequency, Buffer + iOffset, sizeof(RawFrequency));
				uint64 Frequency = RawFrequency < 10'000'000 ? uint64(RawFrequency) * 1000 : uint64(RawFrequency);
				MaxFrequency = fg_Max(MaxFrequency, Frequency);
			}

			return MaxFrequency;
		}

		uint64 fg_PowerManagerEntryMaxFrequency(io_registry_entry_t _Entry)
		{
			// Table 5 covers the fastest cores on all known chips.
			uint64 MaxFrequency = fg_PowerManagerTableMaxFrequency(_Entry, "voltage-states5-sram");
			if (MaxFrequency)
				return MaxFrequency;

			// On chips without table 5, the scan includes the fastest cores' table.
			// When table 5 exists, the lookup assumes it can be read into the inband buffer.
			for (umint iTable = 0; iTable < 64; ++iTable)
			{
				NStr::CFStr128 Property = NStr::CFStr128::CFormat("voltage-states{}-sram") << iTable;
				MaxFrequency = fg_Max(MaxFrequency, fg_PowerManagerTableMaxFrequency(_Entry, Property));
			}

			return MaxFrequency;
		}

		// M1 through M5 store the DVFS tables on pmgr, and M6 stores them on pmgr-child.
		// Use Mach calls because the time subsystem starts during libSystem initialization, before CoreFoundation can run.
		int64 fg_PowerManagerMaxFrequency()
		{
			// MACH_PORT_NULL selects the default main port. kIOMainPortDefault is available from macOS 12.
			io_registry_entry_t PowerManager = IORegistryEntryFromPath(MACH_PORT_NULL, "IODeviceTree:/arm-io/pmgr");
			if (PowerManager != MACH_PORT_NULL)
			{
				auto Cleanup = g_OnScopeExit / [&]
					{
						IOObjectRelease(PowerManager);
					}
				;

				if (uint64 MaxFrequency = fg_PowerManagerEntryMaxFrequency(PowerManager))
					return int64(MaxFrequency);
			}

			// pmgr-child has no known device tree path, so find it by name under arm-io
			io_registry_entry_t ArmIO = IORegistryEntryFromPath(MACH_PORT_NULL, "IODeviceTree:/arm-io");
			if (ArmIO == MACH_PORT_NULL)
				return 0;

			auto CleanupArmIO = g_OnScopeExit / [&]
				{
					IOObjectRelease(ArmIO);
				}
			;

			io_iterator_t Iterator = MACH_PORT_NULL;
			if (IORegistryEntryCreateIterator(ArmIO, kIODeviceTreePlane, kIORegistryIterateRecursively, &Iterator) != KERN_SUCCESS)
				return 0;

			auto CleanupIterator = g_OnScopeExit / [&]
				{
					IOObjectRelease(Iterator);
				}
			;

			while (io_registry_entry_t Entry = IOIteratorNext(Iterator))
			{
				auto Cleanup = g_OnScopeExit / [&]
					{
						IOObjectRelease(Entry);
					}
				;

				io_name_t Name;
				if (IORegistryEntryGetNameInPlane(Entry, kIODeviceTreePlane, Name) != KERN_SUCCESS)
					continue;

				if (NStr::fg_StrCmp(Name, "pmgr-child") != 0 && NStr::fg_StrCmp(Name, "pmgr") != 0)
					continue;

				if (uint64 MaxFrequency = fg_PowerManagerEntryMaxFrequency(Entry))
					return int64(MaxFrequency);
			}

			return 0;
		}

		struct CChipFrequency
		{
			ch8 const *m_pChip;
			int64 m_Frequency;       // Of the fastest cores, in the base chip
			int64 m_FrequencyLarger; // In the Pro, Max and Ultra variants
		};

		// Apple doesn't publish clock frequencies. The fallback values come from the chips' DVFS tables where known and from reviews otherwise.
		constexpr CChipFrequency gc_ChipFrequencies[] =
			{
				{"M6", 4'788'000'000, 4'788'000'000}
				, {"M5", 4'464'000'000, 4'608'000'000}
				, {"M4", 4'400'000'000, 4'512'000'000}
				, {"M3", 4'050'000'000, 4'056'000'000}
				, {"M2", 3'490'000'000, 3'504'000'000}
				, {"M1", 3'204'000'000, 3'228'000'000}
				, {"A18", 4'040'000'000, 4'040'000'000} // MacBook Neo, with an A18 Pro
			}
		;

		bool fg_BrandNamesChip(NStr::CFStr1024 const &_Brand, ch8 const *_pChip)
		{
			NStr::CFStr32 Within = NStr::CFStr32::CFormat(" {} ") << _pChip;
			NStr::CFStr32 AtEnd = NStr::CFStr32::CFormat(" {}") << _pChip;

			return _Brand.f_Find(Within) >= 0 || _Brand.f_EndsWith(AtEnd);
		}
	}
}

int64 NMib::NTime::NPlatform::fg_TimerRaw_GetCPUFrequency()
{
	if (int64 Frequency = fg_PowerManagerMaxFrequency())
		return Frequency;

	NStr::CFStr1024 Name;
	size_t DataSize = 1023;
	int Ret = sysctlbyname("machdep.cpu.brand_string", Name.f_GetStr(1023), &DataSize, nullptr, 0);

	if (Ret != 0)
		return 0;

	bool bLarger = Name.f_Find(" Pro") >= 0 || Name.f_Find(" Max") >= 0 || Name.f_Find(" Ultra") >= 0;
	for (auto const &Chip : gc_ChipFrequencies)
	{
		if (fg_BrandNamesChip(Name, Chip.m_pChip))
			return bLarger ? Chip.m_FrequencyLarger : Chip.m_Frequency;
	}

	return 0;
}

int64 NMib::NTime::NPlatform::fg_Timer_CyclesRawFrequency()
{
#if defined(DArchitecture_arm64) || defined(DArchitecture_arm64e)
	umint Frequency;
	asm volatile("mrs %0, CNTFRQ_EL0" : "=r" (Frequency));
	if (Frequency)
		return Frequency;
	else
		return fg_TimerRaw_PreciseFrequency();
#else
	return fg_TimerRaw_PreciseFrequency();
#endif
}
