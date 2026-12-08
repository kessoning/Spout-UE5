// Copyright (c) 2026 Giovanni Muzio (Kesson)
// SPDX-License-Identifier: MIT
// Spout plugin for Unreal Engine 5 - https://github.com/kessoning/Spout-UE5

#include "SpoutSendConversion.h"

namespace SpoutSendConversion
{
	namespace
	{
		/** How values are encoded: as display (sRGB) values or as linear values. */
		enum class EEncoding : uint8 { Display, Linear };

		bool IsEightBit(EPixelFormat Format)
		{
			return Format == PF_B8G8R8A8 || Format == PF_R8G8B8A8;
		}

		/** How the source's stored values are encoded (see Resolve). */
		EEncoding StoredEncoding(ESource Source, EPixelFormat Format, bool bSrgb)
		{
			if (Source == ESource::Viewport)
			{
				return EEncoding::Display;
			}
			if (Source == ESource::SceneColor)
			{
				return EEncoding::Linear;
			}
			return IsEightBit(Format) && bSrgb ? EEncoding::Display : EEncoding::Linear;
		}

		/** How the pass sees the source's values: an 8-bit sRGB texture is sampled through its sRGB view, decoded. */
		EEncoding SampledEncoding(ESource Source, EPixelFormat Format, bool bSrgb)
		{
			return IsEightBit(Format) && bSrgb ? EEncoding::Linear : StoredEncoding(Source, Format, bSrgb);
		}

		SpoutSendConvert::EColorOp ColorOpBetween(EEncoding From, EEncoding To)
		{
			if (From == To) return SpoutSendConvert::EColorOp::None;
			return To == EEncoding::Display ? SpoutSendConvert::EColorOp::LinearToSrgb : SpoutSendConvert::EColorOp::SrgbToLinear;
		}

		SpoutSendConvert::EAlphaOp AlphaOpFor(ESpoutSendAlpha Alpha, ESource Source)
		{
			switch (Alpha)
			{
			case ESpoutSendAlpha::Opaque: return SpoutSendConvert::EAlphaOp::Opaque;
			case ESpoutSendAlpha::Invert: return SpoutSendConvert::EAlphaOp::Invert;
			case ESpoutSendAlpha::Premultiply: return SpoutSendConvert::EAlphaOp::Premultiply;
			case ESpoutSendAlpha::Auto:
				return Source == ESource::RenderTarget ? SpoutSendConvert::EAlphaOp::None : SpoutSendConvert::EAlphaOp::Opaque;
			default: return SpoutSendConvert::EAlphaOp::None;
			}
		}

		const TCHAR* FormatName(EPixelFormat Format)
		{
			switch (Format)
			{
			case PF_B8G8R8A8: return TEXT("BGRA8");
			case PF_R8G8B8A8: return TEXT("RGBA8");
			case PF_A2B10G10R10: return TEXT("RGB10A2");
			case PF_FloatRGBA: return TEXT("RGBA16F");
			default: return GetPixelFormatString(Format);
			}
		}
	}

	bool MayConvert(const FSpoutSendOptions& Options, ESource Source)
	{
		return AlphaOpFor(Options.Alpha, Source) != SpoutSendConvert::EAlphaOp::None
			|| Options.PublishAs != ESpoutSendFormat::SameAsSource
			|| Options.Color != ESpoutSendColor::Auto
			|| Options.Size != ESpoutSendSize::SameAsSource
			|| Options.bFlipVertically;
	}

	FIntPoint ResolveOutputSize(const FSpoutSendOptions& Options, FIntPoint SourceSize)
	{
		FIntPoint Size = SourceSize;
		if (Options.Size == ESpoutSendSize::Percentage)
		{
			const double Scale = FMath::Clamp(double(Options.SizePercentage), 1.0, 400.0) / 100.0;
			Size = FIntPoint(static_cast<int32>(FMath::RoundToInt(SourceSize.X * Scale)), static_cast<int32>(FMath::RoundToInt(SourceSize.Y * Scale)));
		}
		else if (Options.Size == ESpoutSendSize::Fixed)
		{
			Size = Options.FixedSize;
		}
		return FIntPoint(FMath::Max(Size.X, 1), FMath::Max(Size.Y, 1));
	}

	FPlan Resolve(const FSpoutSendOptions& Options, ESource Source, EPixelFormat SourceFormat, bool bSourceSrgb, FIntPoint SourceSize)
	{
		FPlan Plan;
		Plan.OutputSize = ResolveOutputSize(Options, SourceSize);
		switch (Options.PublishAs)
		{
		case ESpoutSendFormat::Bgra8: Plan.OutputFormat = PF_B8G8R8A8; break;
		case ESpoutSendFormat::Rgba16Float: Plan.OutputFormat = PF_FloatRGBA; break;
		default: Plan.OutputFormat = SourceFormat; break;
		}

		const EEncoding Stored = StoredEncoding(Source, SourceFormat, bSourceSrgb);
		EEncoding Target = Stored;
		if (Options.Color == ESpoutSendColor::SRGB)
		{
			Target = EEncoding::Display;
		}
		else if (Options.Color == ESpoutSendColor::Linear)
		{
			Target = EEncoding::Linear;
		}
		else if (Options.PublishAs == ESpoutSendFormat::Bgra8)
		{
			Target = EEncoding::Display;
		}
		else if (Options.PublishAs == ESpoutSendFormat::Rgba16Float)
		{
			Target = EEncoding::Linear;
		}

		Plan.Params.AlphaOp = AlphaOpFor(Options.Alpha, Source);
		Plan.Params.bFlipVertically = Options.bFlipVertically;
		// Whether anything changes is decided on the stored values; the pass itself works on the sampled ones.
		Plan.bConvert = Stored != Target
			|| Plan.Params.AlphaOp != SpoutSendConvert::EAlphaOp::None
			|| Plan.Params.bFlipVertically
			|| Plan.OutputSize != SourceSize
			|| Plan.OutputFormat != SourceFormat;
		Plan.Params.ColorOp = Plan.bConvert ? ColorOpBetween(SampledEncoding(Source, SourceFormat, bSourceSrgb), Target) : SpoutSendConvert::EColorOp::None;
		return Plan;
	}

	FString Describe(const FPlan& Plan)
	{
		FString Text = FString::Printf(TEXT("%dx%d %s"), Plan.OutputSize.X, Plan.OutputSize.Y, FormatName(Plan.OutputFormat));
		switch (Plan.Params.ColorOp)
		{
		case SpoutSendConvert::EColorOp::LinearToSrgb: Text += TEXT(", encoded to sRGB"); break;
		case SpoutSendConvert::EColorOp::SrgbToLinear: Text += TEXT(", decoded to linear"); break;
		default: break;
		}
		switch (Plan.Params.AlphaOp)
		{
		case SpoutSendConvert::EAlphaOp::Opaque: Text += TEXT(", alpha opaque"); break;
		case SpoutSendConvert::EAlphaOp::Invert: Text += TEXT(", alpha inverted"); break;
		case SpoutSendConvert::EAlphaOp::Premultiply: Text += TEXT(", premultiplied"); break;
		default: break;
		}
		if (Plan.Params.bFlipVertically)
		{
			Text += TEXT(", flipped vertically");
		}
		return Text;
	}
}

namespace
{
	/**
	 * How early, in intervals, a frame may come (see FSpoutFramePacer). Below half an interval, so a game running at
	 * twice the cap never has a frame on the boundary.
	 */
	constexpr double EarlyTolerance = 0.4;
}

bool FSpoutFramePacer::IsDue(double Now, float MaxFrameRate) const
{
	if (MaxFrameRate <= 0.0f || NextDue < 0.0 || MaxFrameRate != Rate)
	{
		return true;
	}
	return Now >= NextDue - EarlyTolerance / double(MaxFrameRate);
}

bool FSpoutFramePacer::TakeFrame(double Now, float MaxFrameRate)
{
	if (MaxFrameRate <= 0.0f)
	{
		NextDue = -1.0;
		Rate = 0.0f;
		return true;
	}
	if (!IsDue(Now, MaxFrameRate))
	{
		return false;
	}
	const double Interval = 1.0 / double(MaxFrameRate);
	if (NextDue < 0.0 || MaxFrameRate != Rate || Now - NextDue > Interval)
	{
		NextDue = Now + Interval;
	}
	else
	{
		NextDue += Interval;
	}
	Rate = MaxFrameRate;
	return true;
}
