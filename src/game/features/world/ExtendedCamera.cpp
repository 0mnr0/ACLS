#include "core/commands/FloatCommand.hpp"
#include "core/commands/LoopedCommand.hpp"
#include "core/dma/IMemory.hpp"
#include "core/memory/ModuleMgr.hpp"
#include "core/util/Joaat.hpp"
#include "game/pointers/Pointers.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace YimMenu::Features
{
	static FloatCommand _CameraDistanceMultiplier{
	    "cameradistancemultiplier",
	    "Camera Distance Multiplier",
	    "Multiplier for third-person camera distance (1.0 - 5.0)",
	    1.0f,
	    5.0f,
	    2.0f};

	static FloatCommand _CameraHeightMultiplier{
	    "cameraheightmultiplier",
	    "Camera Height Multiplier",
	    "Multiplier for third-person camera height (1.0 - 2.5)",
	    1.0f,
	    2.5f,
	    1.0f};

	struct ScalePair
	{
		float f0;
		float f1;
	};

	static constexpr std::ptrdiff_t k_ActiveCameraOffset     = 0x2C0;
	static constexpr std::ptrdiff_t k_ActiveCameraAltOffset  = 0x3C0;
	static constexpr std::ptrdiff_t k_CamMetaOffset0         = 0x10;
	static constexpr std::ptrdiff_t k_CamMetaOffset1         = 0x230;
	static constexpr std::ptrdiff_t k_PivotStructOffset      = 0xB0;
	static constexpr std::ptrdiff_t k_PivotHeightRatioOffset = 0xBC;
	static constexpr std::ptrdiff_t k_ControlHelperOffset    = 0x450;
	static constexpr std::ptrdiff_t k_ControlHelperMeta0     = 0x10;
	static constexpr std::ptrdiff_t k_ControlHelperMeta1     = 0x18;
	static constexpr std::ptrdiff_t k_ViewModeSettingsBase   = 0x28;
	static constexpr std::ptrdiff_t k_ViewModeSettingsStride = 0x10;
	static constexpr std::ptrdiff_t k_ViewModeScaleOffset    = 0x08;
	static constexpr int            k_ThirdPersonModeCount   = 3; // 0 = Near, 1 = Medium, 2 = Far

	class ExtendedCamera : public LoopedCommand
	{
		using LoopedCommand::LoopedCommand;

		struct SavedEntry
		{
			std::uintptr_t entryAddr{};
			ScalePair      orig{};
		};

		std::unordered_map<std::uintptr_t, SavedEntry> m_Originals;
		std::unordered_map<std::uintptr_t, SavedEntry> m_HeightOriginals;

		static bool IsInGameModule(std::uintptr_t addr, std::uintptr_t modBase, std::uintptr_t modEnd)
		{
			return addr >= modBase && addr < modEnd;
		}

		static bool HasModuleVtable(std::uintptr_t obj, std::uintptr_t modBase, std::uintptr_t modEnd)
		{
			if (!IMemory::IsValidUserAddress(obj))
				return false;
			const auto vt = g_Memory->Read<std::uintptr_t>(obj).value_or(0);
			return IsInGameModule(vt, modBase, modEnd);
		}

		static void RestoreMap(std::unordered_map<std::uintptr_t, SavedEntry>& entries, std::uintptr_t modBase, std::uintptr_t modEnd)
		{
			for (const auto& [addr, saved] : entries)
			{
				if (HasModuleVtable(saved.entryAddr, modBase, modEnd))
					g_Memory->Write<ScalePair>(addr, saved.orig);
			}
			entries.clear();
		}

		static void ApplyScaledPair(std::unordered_map<std::uintptr_t, SavedEntry>& originals,
		    std::uintptr_t entryAddr,
		    std::uintptr_t valueAddr,
		    float mult,
		    float minOrig,
		    float maxOrig,
		    bool skipUnchangedOnInsert)
		{
			const auto cur = g_Memory->Read<ScalePair>(valueAddr);
			if (!cur)
				return;

			auto it = originals.find(valueAddr);
			if (it == originals.end())
			{
				if (skipUnchangedOnInsert && mult <= 1.0001f)
					return;
				if (!std::isfinite(cur->f0) || !std::isfinite(cur->f1) || cur->f0 < minOrig || cur->f0 > maxOrig || cur->f1 < minOrig || cur->f1 > maxOrig)
					return;
				it = originals.emplace(valueAddr, SavedEntry{entryAddr, *cur}).first;
			}

			const ScalePair target{it->second.orig.f0 * mult, it->second.orig.f1 * mult};
			if (std::fabs(cur->f0 - target.f0) > 1e-4f || std::fabs(cur->f1 - target.f1) > 1e-4f)
				g_Memory->Write<ScalePair>(valueAddr, target);
		}

		void RestoreOriginals()
		{
			if (!Pointers.Initialized || !g_Memory)
			{
				m_Originals.clear();
				m_HeightOriginals.clear();
				return;
			}

			const auto gta5 = ModuleMgr.Get("GTA5_Enhanced.exe"_J);
			if (gta5 && gta5->Valid())
			{
				const auto modBase = gta5->Base();
				const auto modEnd  = gta5->End();
				RestoreMap(m_Originals, modBase, modEnd);
				RestoreMap(m_HeightOriginals, modBase, modEnd);
			}
			else
			{
				m_Originals.clear();
				m_HeightOriginals.clear();
			}
		}

	public:
		virtual bool ShouldSaveState() const override
		{
			return false;
		}

		virtual void OnTick() override
		{
			if (!Pointers.Initialized || !Pointers.CamGameplayDirector || !g_Memory)
			{
				m_Originals.clear();
				m_HeightOriginals.clear();
				return;
			}

			if (Pointers.IsSessionStarted && !g_Memory->Read<bool>(Pointers.IsSessionStarted).value_or(false))
				return;

			const auto gta5 = ModuleMgr.Get("GTA5_Enhanced.exe"_J);
			if (!gta5 || !gta5->Valid())
				return;

			const auto modBase = gta5->Base();
			const auto modEnd  = gta5->End();

			const auto gp = g_Memory->Read<std::uintptr_t>(Pointers.CamGameplayDirector).value_or(0);
			if (!HasModuleVtable(gp, modBase, modEnd))
				return;

			auto cam = g_Memory->Read<std::uintptr_t>(gp + k_ActiveCameraOffset).value_or(0);
			if (!cam)
				cam = g_Memory->Read<std::uintptr_t>(gp + k_ActiveCameraAltOffset).value_or(0);
			if (!HasModuleVtable(cam, modBase, modEnd))
				return;

			const auto camMeta0 = g_Memory->Read<std::uintptr_t>(cam + k_CamMetaOffset0).value_or(0);
			const auto camMeta1 = g_Memory->Read<std::uintptr_t>(cam + k_CamMetaOffset1).value_or(0);
			if (camMeta1 && camMeta0 == camMeta1 && HasModuleVtable(camMeta1, modBase, modEnd))
			{
				const auto pivotStructAddr = camMeta1 + k_PivotStructOffset;
				if (HasModuleVtable(pivotStructAddr, modBase, modEnd))
				{
					const float heightMult = std::clamp(_CameraHeightMultiplier.GetState(), 1.0f, 2.5f);
					ApplyScaledPair(m_HeightOriginals, pivotStructAddr, camMeta1 + k_PivotHeightRatioOffset, heightMult, 0.1f, 3.0f, true);
				}
			}

			const auto ctrl = g_Memory->Read<std::uintptr_t>(cam + k_ControlHelperOffset).value_or(0);
			if (!HasModuleVtable(ctrl, modBase, modEnd))
				return;

			const auto meta0 = g_Memory->Read<std::uintptr_t>(ctrl + k_ControlHelperMeta0).value_or(0);
			const auto meta1 = g_Memory->Read<std::uintptr_t>(ctrl + k_ControlHelperMeta1).value_or(0);
			if (!meta1 || meta0 != meta1 || !HasModuleVtable(meta1, modBase, modEnd))
				return;

			const float mult = std::clamp(_CameraDistanceMultiplier.GetState(), 1.0f, 5.0f);

			for (int mode = 0; mode < k_ThirdPersonModeCount; ++mode)
			{
				const auto entryAddr = meta1 + k_ViewModeSettingsBase + static_cast<std::ptrdiff_t>(mode) * k_ViewModeSettingsStride;
				if (!HasModuleVtable(entryAddr, modBase, modEnd))
					continue;

				ApplyScaledPair(m_Originals, entryAddr, entryAddr + k_ViewModeScaleOffset, mult, 0.2f, 3.0f, false);
			}
		}

		virtual void OnDisable() override
		{
			RestoreOriginals();
		}
	};

	static ExtendedCamera _ExtendedCamera{
	    "extendedcamera",
	    "Camera Distance Multiplier",
	    "Multiplies third-person camera distance (near, medium, far views) by 1x - 5x"};
}
