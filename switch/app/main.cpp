// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// Copyright(c) 2026: PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
// SPDX-License-Identifier: GPL-3.0+

#include "common/Console.h"
#include "common/FileSystem.h"
#include "common/Path.h"

#include <cstdlib> // setenv
#include <cstdio>  // FILE, fopen
#include <dirent.h>
#include <sys/stat.h>

#include "pcsx2/Config.h"
#include "pcsx2/Host.h"
#include "pcsx2/INISettingsInterface.h"
#include "pcsx2/ImGui/FullscreenUI.h"
#include "pcsx2/ImGui/ImGuiManager.h"
#include "pcsx2/Input/InputManager.h"
#include "pcsx2/MTGS.h"
#include "pcsx2/SIO/Pad/Pad.h"
#include "pcsx2/SIO/Pad/PadDualshock2.h"
#include "pcsx2/VMManager.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <thread>

#include "common/Horizon/Horizon.h"

#include "HorizonHost.h"

namespace
{
	constexpr const char* ARMSX2_ROOT = "sdmc:/switch/armsx2";
	constexpr const char* GAMES_DIR = "sdmc:/switch/armsx2/games";
	constexpr const char* LOG_PATH = "sdmc:/switch/armsx2/armsx2.log";

	constexpr u64 INPUT_POLL_NS = 16'000'000ULL;
	// CPU-thread idle tick while no VM is running
	constexpr u64 IDLE_POLL_NS = 8'000'000ULL;

	constexpr float STICK_DEADZONE = 0.15f;

	// Hold '+' and '-' together to open the FullscreenUI pause menu
	constexpr u64 MENU_COMBO = HidNpadButton_Plus | HidNpadButton_Minus;

	std::unique_ptr<INISettingsInterface> s_settings_interface;

	struct ButtonMap
	{
		u64 nx;
		PadDualshock2::Inputs ps2;
	};
	constexpr ButtonMap BUTTON_MAP[] = {
		{HidNpadButton_Up, PadDualshock2::Inputs::PAD_UP},
		{HidNpadButton_Down, PadDualshock2::Inputs::PAD_DOWN},
		{HidNpadButton_Left, PadDualshock2::Inputs::PAD_LEFT},
		{HidNpadButton_Right, PadDualshock2::Inputs::PAD_RIGHT},
		{HidNpadButton_X, PadDualshock2::Inputs::PAD_TRIANGLE},
		{HidNpadButton_A, PadDualshock2::Inputs::PAD_CIRCLE},
		{HidNpadButton_B, PadDualshock2::Inputs::PAD_CROSS},
		{HidNpadButton_Y, PadDualshock2::Inputs::PAD_SQUARE},
		{HidNpadButton_Minus, PadDualshock2::Inputs::PAD_SELECT},
		{HidNpadButton_Plus, PadDualshock2::Inputs::PAD_START},
		{HidNpadButton_L, PadDualshock2::Inputs::PAD_L1},
		{HidNpadButton_R, PadDualshock2::Inputs::PAD_R1},
		{HidNpadButton_ZL, PadDualshock2::Inputs::PAD_L2},
		{HidNpadButton_ZR, PadDualshock2::Inputs::PAD_R2},
		{HidNpadButton_StickL, PadDualshock2::Inputs::PAD_L3},
		{HidNpadButton_StickR, PadDualshock2::Inputs::PAD_R3},
	};

	// Map by physical position rather than meaning
	struct NavMap
	{
		u64 nx;
		GenericInputBinding generic;
	};
	constexpr NavMap NAV_MAP[] = {
		{HidNpadButton_Up, GenericInputBinding::DPadUp},
		{HidNpadButton_Down, GenericInputBinding::DPadDown},
		{HidNpadButton_Left, GenericInputBinding::DPadLeft},
		{HidNpadButton_Right, GenericInputBinding::DPadRight},
		{HidNpadButton_B, GenericInputBinding::Cross},
		{HidNpadButton_A, GenericInputBinding::Circle},
		{HidNpadButton_Y, GenericInputBinding::Square},
		{HidNpadButton_X, GenericInputBinding::Triangle},
		{HidNpadButton_L, GenericInputBinding::L1},
		{HidNpadButton_R, GenericInputBinding::R1},
		{HidNpadButton_ZL, GenericInputBinding::L2},
		{HidNpadButton_ZR, GenericInputBinding::R2},
		{HidNpadButton_Minus, GenericInputBinding::Select},
		{HidNpadButton_Plus, GenericInputBinding::Start},
	};

	float ApplyDeadzone(s32 raw)
	{
		const float v = std::clamp(static_cast<float>(raw) / static_cast<float>(JOYSTICK_MAX), -1.0f, 1.0f);
		const float mag = std::fabs(v);
		if (mag < STICK_DEADZONE)
			return 0.0f;
		const float scaled = (mag - STICK_DEADZONE) / (1.0f - STICK_DEADZONE);
		return (v < 0.0f) ? -scaled : scaled;
	}

	void ApplyStick(const HidAnalogStickState& s, PadDualshock2::Inputs left, PadDualshock2::Inputs right,
		PadDualshock2::Inputs up, PadDualshock2::Inputs down)
	{
		const float x = ApplyDeadzone(s.x);
		const float y = ApplyDeadzone(s.y);
		Pad::SetControllerState(0, static_cast<u32>(right), x > 0.0f ? x : 0.0f);
		Pad::SetControllerState(0, static_cast<u32>(left), x < 0.0f ? -x : 0.0f);
		Pad::SetControllerState(0, static_cast<u32>(up), y > 0.0f ? y : 0.0f);
		Pad::SetControllerState(0, static_cast<u32>(down), y < 0.0f ? -y : 0.0f);
	}

	void FeedGamePad(PadState& pad, u64 held)
	{
		for (const ButtonMap& m : BUTTON_MAP)
			Pad::SetControllerState(0, static_cast<u32>(m.ps2), (held & m.nx) ? 1.0f : 0.0f);

		ApplyStick(padGetStickPos(&pad, 0), PadDualshock2::Inputs::PAD_L_LEFT, PadDualshock2::Inputs::PAD_L_RIGHT,
			PadDualshock2::Inputs::PAD_L_UP, PadDualshock2::Inputs::PAD_L_DOWN);
		ApplyStick(padGetStickPos(&pad, 1), PadDualshock2::Inputs::PAD_R_LEFT, PadDualshock2::Inputs::PAD_R_RIGHT,
			PadDualshock2::Inputs::PAD_R_UP, PadDualshock2::Inputs::PAD_R_DOWN);
	}

	void FeedNav(u64 held, u64 changed)
	{
		for (const NavMap& m : NAV_MAP)
		{
			if (changed & m.nx)
				ImGuiManager::ProcessGenericInputEvent(m.generic, InputLayout::Nintendo, (held & m.nx) ? 1.0f : 0.0f);
		}
	}

	void SetupSettings()
	{
		const std::string ini_path = Path::Combine(ARMSX2_ROOT, "armsx2.ini");
		s_settings_interface = std::make_unique<INISettingsInterface>(ini_path);
		Host::Internal::SetBaseSettingsLayer(s_settings_interface.get());
		s_settings_interface->Load();

		if (s_settings_interface->IsEmpty())
		{
			INFO_LOG("No settings found; writing default settings to {}", ini_path);
			VMManager::SetDefaultSettings(*s_settings_interface, true, true, true, true, true);

			s_settings_interface->SetStringValue("Filenames", "Game", "");
			s_settings_interface->SetIntValue("EmuCore/GS", "Renderer", static_cast<int>(GSRendererType::VK));
			s_settings_interface->SetStringValue("EmuCore/GS", "AspectRatio", "4:3");
			s_settings_interface->SetIntValue("EmuCore/GS", "deinterlace_mode", static_cast<int>(GSInterlaceMode::Off));
			s_settings_interface->SetStringValue("SPU2/Output", "Backend", "Horizon");
			s_settings_interface->SetBoolValue("EmuCore/GS", "FrameLimitEnable", false);
			s_settings_interface->SetIntValue("EmuCore/GS", "VsyncEnable", 0);
			s_settings_interface->SetBoolValue("UI", "EnableFullscreenUI", true);
			s_settings_interface->AddToStringList("GameList", "RecursivePaths", GAMES_DIR);
			s_settings_interface->SetBoolValue("Achievements", "Enabled", false);
			s_settings_interface->SetBoolValue("InputSources", "SDL", false);
			s_settings_interface->SetBoolValue("Logging", "EnableSystemConsole", true);
			s_settings_interface->SetBoolValue("Logging", "EnableFileLogging", false);
			s_settings_interface->SetBoolValue("Logging", "EnableVerbose", false);
			s_settings_interface->Save();
		}

		VMManager::Internal::LoadStartupSettings();
		EmuFolders::EnsureFoldersExist();
	}

	// Boot a disc image directly when passed as argv[1]
	void BootImage(std::string path)
	{
		VMBootParameters params;
		params.filename = std::move(path);

		INFO_LOG("Booting image: {}", params.filename);
		if (VMManager::Initialize(std::move(params)))
			VMManager::SetState(VMState::Running);
		else
			ERROR_LOG("VMManager::Initialize() failed for the launch image");
	}

	// Recursively copy a directory tree. Works with a romfs:/ source and an sdmc:/ destination
	// (devkitPro newlib supports opendir/readdir/stat/fopen on both). Used to extract the
	// resources bundled in the .nro to the SD on first boot, so a fresh install is just the .nro.
	void CopyTree(const std::string& src_dir, const std::string& dst_dir)
	{
		mkdir(dst_dir.c_str(), 0777);
		DIR* d = opendir(src_dir.c_str());
		if (!d)
			return;
		for (struct dirent* e = readdir(d); e != nullptr; e = readdir(d))
		{
			const std::string name = e->d_name;
			if (name == "." || name == "..")
				continue;
			const std::string s = src_dir + "/" + name;
			const std::string t = dst_dir + "/" + name;
			struct stat st;
			if (stat(s.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
			{
				CopyTree(s, t);
				continue;
			}
			FILE* in = std::fopen(s.c_str(), "rb");
			if (!in)
				continue;
			FILE* out = std::fopen(t.c_str(), "wb");
			if (out)
			{
				char buf[16384];
				size_t n;
				while ((n = std::fread(buf, 1, sizeof(buf), in)) > 0)
					std::fwrite(buf, 1, n, out);
				std::fclose(out);
			}
			std::fclose(in);
		}
		closedir(d);
	}
} // namespace

void Host::CommitBaseSettingChanges()
{
	auto lock = Host::GetSettingsLock();
	if (s_settings_interface)
		s_settings_interface->Save();
}

int main(int argc, char** argv)
{
	// switch-nvk (NVK on GM20B/Maxwell) gates physical-device exposure behind this env var;
	// without it vkEnumeratePhysicalDevices returns 0 GPUs. Mirrors the proven smoke setup.
	// Must be set before the Vulkan backend creates its instance.
	setenv("NVK_I_WANT_A_BROKEN_VULKAN_DRIVER", "1", 1);
	setenv("MESA_SHADER_CACHE_DISABLE", "1", 1); // Mesa's on-disk cache misbehaves on FsFs
	// Perf test build: all logging silenced. No MESA_LOG_FILE (no SD I/O), no nxlink stdio redirect.

	// Socket left up so nxlink can still push the .nro, but stdout/stderr are NOT redirected.
	const bool have_socket = R_SUCCEEDED(socketInitializeDefault());

	mkdir("sdmc:/switch", 0777);
	mkdir(ARMSX2_ROOT, 0777);
	mkdir(GAMES_DIR, 0777);

	// Perf test build: silence everything (no console, no SD file log).
	Log::SetTimestampsEnabled(false);
	Log::SetConsoleOutputLevel(LOGLEVEL_NONE);
	Log::SetFileOutputLevel(LOGLEVEL_NONE, LOG_PATH);

	INFO_LOG("================ ARMSX2-NX ================");
	INFO_LOG("Logging to {}", LOG_PATH);

	// Mount the romfs (bundles the PCSX2 resources; also DK3D .dksh shaders when built with deko3d)
	const bool have_romfs = R_SUCCEEDED(romfsInit());
	if (!have_romfs)
		ERROR_LOG("romfsInit() failed; bundled resources unavailable. Ensure resources exist on the SD.");

	EmuFolders::AppRoot = ARMSX2_ROOT;
	EmuFolders::DataRoot = ARMSX2_ROOT;
	EmuFolders::SetResourcesDirectory();

	// Self-contained install: the .nro bundles the PCSX2 resources in its romfs. Extract them to
	// the SD on first boot if missing, so a fresh install only needs the .nro (+ user BIOS + games).
	if (have_romfs)
	{
		const std::string res_marker = Path::Combine(EmuFolders::Resources,
			"shaders" FS_OSPATH_SEPARATOR_STR "vulkan" FS_OSPATH_SEPARATOR_STR "tfx.glsl");
		if (!FileSystem::FileExists(res_marker.c_str()))
		{
			INFO_LOG("Resources not found on SD; extracting bundled resources from romfs to {}", EmuFolders::Resources);
			CopyTree("romfs:/resources", EmuFolders::Resources);
		}
	}

	SetupSettings();

	INFO_LOG("BIOS directory: {}", EmuFolders::Bios);
	const std::string bios = s_settings_interface->GetStringValue("Filenames", "BIOS", "");
	if (bios.empty())
		ERROR_LOG("No BIOS configured. Put a dumped BIOS in {} and set [Filenames] BIOS=<file> "
				  "in armsx2.ini", EmuFolders::Bios);
	else
		INFO_LOG("Configured BIOS: {}", bios);

	// Point ImGui at its fonts
	ImGuiManager::SetFontPathAndRange(
		Path::Combine(EmuFolders::Resources, "fonts" FS_OSPATH_SEPARATOR_STR "Roboto-Regular.ttf"), {});

	if (!VMManager::Internal::CPUThreadInitialize())
	{
		ERROR_LOG("CPUThreadInitialize() failed. Aborting...");
		VMManager::Internal::CPUThreadShutdown();
		if (have_romfs)
			romfsExit();
		if (have_socket)
			socketExit();
		return 1;
	}

	VMManager::ApplySettings();

	HorizonHost::SetCPUThread();

	if (!MTGS::WaitForOpen())
	{
		ERROR_LOG("Failed to open GS; aborting.");
		VMManager::Internal::CPUThreadShutdown();
		if (have_romfs)
			romfsExit();
		if (have_socket)
			socketExit();
		return 1;
	}

	const bool enable_fsui = s_settings_interface->GetBoolValue("UI", "EnableFullscreenUI", true);
	if (enable_fsui)
	{
		MTGS::RunOnGSThread(&ImGuiManager::InitializeFullscreenUI);
		Host::RefreshGameListAsync(false);
	}

	padConfigureInput(1, HidNpadStyleSet_NpadStandard);
	PadState pad;
	padInitializeDefault(&pad);

	std::string boot_image;
	if (argc > 1 && argv[1] && argv[1][0])
		boot_image = argv[1];

	if (!boot_image.empty() && FileSystem::FileExists(boot_image.c_str()))
		BootImage(std::move(boot_image));
	else if (!boot_image.empty())
		ERROR_LOG("Launch image not found: {}. Returing to game selector.", boot_image);
	else if (!enable_fsui)
		INFO_LOG("FullscreenUI disabled and no launch image. Please provide a target to display.");

	std::atomic_bool stop_loop{false};
	std::thread input_thread([&]() {
		u64 prev_held = 0;
		bool prev_menu_combo = false;
		while (!stop_loop.load(std::memory_order_relaxed))
		{
			padUpdate(&pad);
			const u64 held = padGetButtons(&pad);
			const u64 changed = held ^ prev_held;
			prev_held = held;

			const bool fsui_active = FullscreenUI::HasActiveWindow();
			if (fsui_active)
				FeedNav(held, changed);
			else if (VMManager::HasValidVM())
				FeedGamePad(pad, held);

			const bool menu_combo = (held & MENU_COMBO) == MENU_COMBO;
			if (menu_combo && !prev_menu_combo)
			{
				if (FullscreenUI::IsInitialized() && VMManager::HasValidVM())
					FullscreenUI::OpenPauseMenu();
				else if (!FullscreenUI::IsInitialized())
					HorizonHost::RequestExit();
			}
			prev_menu_combo = menu_combo;

			svcSleepThread(INPUT_POLL_NS);
		}
	});

	while (!HorizonHost::IsExitRequested())
	{
		Host::PumpMessagesOnCPUThread();

		switch (VMManager::GetState())
		{
			case VMState::Running:
				VMManager::Execute(); // returns when paused or stopping
				break;

			case VMState::Stopping:
				VMManager::Shutdown(false);
				break;

			default:
				// Idle while the GS thread presents FullscreenUI
				svcSleepThread(IDLE_POLL_NS);
				break;
		}
	}

	stop_loop.store(true, std::memory_order_relaxed);
	input_thread.join();

	Host::CancelGameListRefresh();

	if (VMManager::GetState() != VMState::Shutdown)
		VMManager::Shutdown(false);

	MTGS::WaitForClose();
	VMManager::Internal::CPUThreadShutdown();
	INFO_LOG("================ Exiting ================");

	if (have_romfs)
		romfsExit();
	if (have_socket)
		socketExit();
	return 0;
}
