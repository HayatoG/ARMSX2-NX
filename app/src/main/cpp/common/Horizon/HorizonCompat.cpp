// SPDX-FileCopyrightText: 2002-2026 PCSX2 Dev Team
// Copyright(c) 2026: PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
// SPDX-License-Identifier: GPL-3.0+

// Definitions of things the compiler complained about

#include "common/FileSystem.h"
#include "common/HTTPDownloader.h"

#include <cerrno>
#include <cstddef>
#include <malloc.h>
#include <memory>
#include <string>

// Weak so the switch-nvk libc shim (switch_libc_shim.o, inside libvulkan.a) can provide the
// strong definition when the Vulkan backend is linked; otherwise these stand alone.
extern "C" __attribute__((weak)) int posix_memalign(void** memptr, size_t alignment, size_t size)
{
	void* const p = memalign(alignment, size);
	if (!p)
		return ENOMEM;
	*memptr = p;
	return 0;
}

extern "C" __attribute__((weak)) int lockf(int fd, int cmd, off_t len)
{
	(void)fd;
	(void)cmd;
	(void)len;
	return 0;
}

int FileSystem::OpenFDFileContent(const char* filename)
{
	(void)filename;
	return -1;
}

std::unique_ptr<HTTPDownloader> HTTPDownloader::Create(std::string user_agent)
{
	(void)user_agent;
	return nullptr;
}
