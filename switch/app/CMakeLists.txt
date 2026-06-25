# ARMSX2 Switch application

add_executable(armsx2
	main.cpp
	HorizonHost.cpp
)

target_include_directories(armsx2 PRIVATE ${CMAKE_SOURCE_DIR})

set(ARMSX2_CORE_LINK_TARGETS PCSX2)
if(TARGET PCSX2_LTO)
	list(APPEND ARMSX2_CORE_LINK_TARGETS PCSX2_LTO)
endif()

# ---------------------------------------------------------------------------
# Vulkan backend: link the switch-nvk (NVK) static driver.
# package-nvk.sh produces ONE fat libvulkan.a (the NVK ICD + all Mesa support
# archives, incl. Rust rlibs + the winsys shims drm_shim/libc/compat/loaderless).
#
# Link recipe mirrors switch-nvk/winsys/build-exe-linktest.sh, which --whole-archives the
# NVK driver so the whole ICD + winsys (drm_shim's drmGetDevices2 enumeration, the WSI, the
# libc/loaderless shims) is pulled even though it is reached only via dispatch tables.
#  - The driver is the single fat libvulkan.a (package-nvk.sh merged libnvk.a + 18 support
#    archives + the 4 winsys .o). Whole-archiving the merged blob also pulls the Rust support
#    rlibs, whose monomorphised core/alloc symbols are duplicated across CGUs -> tolerate with
#    --allow-multiple-definition (the dup definitions are identical; the linker keeps the first).
#    (Without whole-archive the drm_shim never gets pulled -> vkEnumeratePhysicalDevices = 0 GPUs.)
#  - Loaderless ICD needs --wrap=vk_icdGetInstanceProcAddr; the libc shim needs --wrap on
#    open/close/stat/lstat (routes /dev/dri/renderD128).
#  - Mesa's libxmlconfig (driconf) needs expat (XML_*) -> link the switch portlib.
# Everything precedes the toolchain's trailing -lnx (libvulkan.a calls into libnx).
# ---------------------------------------------------------------------------
if(USE_VULKAN)
	set(SWITCH_NVK_DIR "D:/switch-nvk" CACHE PATH "Path to the switch-nvk repo (provides nvk-switch/lib/libvulkan.a)")
	set(SWITCH_NVK_LIB "${SWITCH_NVK_DIR}/nvk-switch/lib/libvulkan.a")
	if(NOT EXISTS "${SWITCH_NVK_LIB}")
		message(FATAL_ERROR "switch-nvk libvulkan.a not found at ${SWITCH_NVK_LIB}. "
			"Build it with package-nvk.sh or set -DSWITCH_NVK_DIR=<path>.")
	endif()
	find_library(EXPAT_LIB NAMES expat libexpat)
	if(NOT EXPAT_LIB)
		message(FATAL_ERROR "libexpat not found (needed by Mesa driconf). Install switch-libexpat.")
	endif()
endif()

target_link_libraries(armsx2 PRIVATE
	-Wl,--start-group
	${ARMSX2_CORE_LINK_TARGETS}
	PCSX2_FLAGS
	-Wl,--end-group
)

if(USE_VULKAN)
	target_link_libraries(armsx2 PRIVATE
		-Wl,--allow-multiple-definition
		-Wl,--whole-archive "${SWITCH_NVK_LIB}" -Wl,--no-whole-archive
		"${EXPAT_LIB}"
		-Wl,--wrap=vk_icdGetInstanceProcAddr
		-Wl,--wrap=open -Wl,--wrap=close -Wl,--wrap=stat -Wl,--wrap=lstat
	)
endif()

if(USE_DEKO3D)
	# Must precede the toolchain's -lnx
	target_link_libraries(armsx2 PRIVATE deko3d)
endif()

# Pre-compile deko3d shaders with uam (only needed for the DK3D fallback backend)
if(USE_DEKO3D)
find_program(UAM_EXE NAMES uam PATHS "$ENV{DEVKITPRO}/tools/bin" "${DEVKITPRO}/tools/bin" "/opt/devkitpro/tools/bin")
if(NOT UAM_EXE)
	message(FATAL_ERROR "uam not found. This is required to build the DK3D backend")
endif()

set(DK3D_SHADER_SRC_DIR "${CMAKE_SOURCE_DIR}/pcsx2/GS/Renderers/DK3D/shaders")
set(DK3D_ROMFS_DIR "${CMAKE_CURRENT_BINARY_DIR}/romfs")
set(DK3D_ROMFS_SHADER_DIR "${DK3D_ROMFS_DIR}/shaders")
file(MAKE_DIRECTORY "${DK3D_ROMFS_SHADER_DIR}")

set(DK3D_DKSH_FILES "")

# Compile each glsl to dksh with uam. STAGE is the -s argument.
function(dk3d_add_shader NAME STAGE)
	add_custom_command(
		OUTPUT "${DK3D_ROMFS_SHADER_DIR}/${NAME}.dksh"
		COMMAND "${UAM_EXE}" -s ${STAGE} -o "${DK3D_ROMFS_SHADER_DIR}/${NAME}.dksh" "${DK3D_SHADER_SRC_DIR}/${NAME}.glsl"
		DEPENDS "${DK3D_SHADER_SRC_DIR}/${NAME}.glsl"
		COMMENT "uam ${STAGE}: ${NAME}.glsl -> ${NAME}.dksh"
		VERBATIM
	)
	set(DK3D_DKSH_FILES ${DK3D_DKSH_FILES} "${DK3D_ROMFS_SHADER_DIR}/${NAME}.dksh" PARENT_SCOPE)
endfunction()

dk3d_add_shader(convert_vsh vert)
dk3d_add_shader(texture_fsh frag)
dk3d_add_shader(convert_fsh frag)
dk3d_add_shader(convert_int_fsh frag)
dk3d_add_shader(downsample_fsh frag)
dk3d_add_shader(clut_fsh frag)
dk3d_add_shader(convert_8i_fsh frag)
dk3d_add_shader(date_fsh frag)
dk3d_add_shader(primid_init_fsh frag)
dk3d_add_shader(tfx_vsh vert)
dk3d_add_shader(tfx_fsh frag)
dk3d_add_shader(interlace_fsh frag)
dk3d_add_shader(shadeboost_fsh frag)
dk3d_add_shader(fxaa_fsh frag)
dk3d_add_shader(merge_fsh frag)
dk3d_add_shader(yuv_fsh frag)
dk3d_add_shader(imgui_vsh vert)
dk3d_add_shader(imgui_fsh frag)

# CAS needs the AMD FidelityFX headers inlined
set(DK3D_FFX_DIR "${CMAKE_SOURCE_DIR}/../assets/resources/shaders/common")
set(DK3D_CAS_GEN "${CMAKE_CURRENT_BINARY_DIR}/cas_csh.gen.glsl")
add_custom_command(
	OUTPUT "${DK3D_CAS_GEN}"
	COMMAND "${CMAKE_COMMAND}"
		-DIN=${DK3D_SHADER_SRC_DIR}/cas_csh.glsl
		-DFFX_A=${DK3D_FFX_DIR}/ffx_a.h
		-DFFX_CAS=${DK3D_FFX_DIR}/ffx_cas.h
		-DOUT=${DK3D_CAS_GEN}
		-P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/inline_shader_includes.cmake"
	DEPENDS "${DK3D_SHADER_SRC_DIR}/cas_csh.glsl" "${DK3D_FFX_DIR}/ffx_a.h" "${DK3D_FFX_DIR}/ffx_cas.h"
		"${CMAKE_CURRENT_SOURCE_DIR}/cmake/inline_shader_includes.cmake"
	COMMENT "Inlining ffx includes"
	VERBATIM
)
add_custom_command(
	OUTPUT "${DK3D_ROMFS_SHADER_DIR}/cas_csh.dksh"
	COMMAND "${UAM_EXE}" -s comp -o "${DK3D_ROMFS_SHADER_DIR}/cas_csh.dksh" "${DK3D_CAS_GEN}"
	DEPENDS "${DK3D_CAS_GEN}"
	COMMENT "uam comp cas_csh.dksh"
	VERBATIM
)
list(APPEND DK3D_DKSH_FILES "${DK3D_ROMFS_SHADER_DIR}/cas_csh.dksh")

add_custom_target(armsx2_shaders DEPENDS ${DK3D_DKSH_FILES})
endif() # USE_DEKO3D

# --- romfs: ALWAYS bundle the PCSX2 resources so the .nro is self-contained ---
# The Vulkan backend compiles shaders/vulkan/*.glsl at runtime via glslang; fullscreenui/
# fonts/GameIndex are also read from the resources dir. main.cpp extracts these to the SD on
# first boot if missing, so a fresh install only needs the .nro (+ user BIOS + games).
set(ARMSX2_ROMFS_DIR "${CMAKE_CURRENT_BINARY_DIR}/romfs")
file(REMOVE_RECURSE "${ARMSX2_ROMFS_DIR}/resources")
if(NOT USE_DEKO3D)
	# Drop any stale DK3D .dksh left in the cached romfs dir so a VK-only .nro stays clean.
	file(REMOVE_RECURSE "${ARMSX2_ROMFS_DIR}/shaders")
endif()
file(COPY "${CMAKE_SOURCE_DIR}/../assets/resources" DESTINATION "${ARMSX2_ROMFS_DIR}")

dkp_add_asset_target(armsx2_romfs "${ARMSX2_ROMFS_DIR}")
if(USE_DEKO3D)
	add_dependencies(armsx2_romfs armsx2_shaders)
	set_property(TARGET armsx2_romfs APPEND PROPERTY DKP_ASSET_FILES ${DK3D_DKSH_FILES})
endif()

# Package an .nro
nx_generate_nacp(OUTPUT armsx2.nacp
	NAME "ARMSX2"
	AUTHOR "ARMSX2 Team \& PalindromicBreadLoaf"
	VERSION "1.2.0"
)
# The romfs bundles resources/ (always) + DK3D .dksh shaders (if USE_DEKO3D).
nx_create_nro(armsx2
	OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/armsx2nx.nro"
	NACP "${CMAKE_CURRENT_BINARY_DIR}/armsx2.nacp"
	ICON "${CMAKE_CURRENT_SOURCE_DIR}/icon.jpg"
	ROMFS armsx2_romfs)
