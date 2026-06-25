# ARMSX2-NX — Integração do backend Vulkan (NVK) em substituição ao deko3d

> **Objetivo:** trocar o backend gráfico do Switch de **deko3d (DK3D)** para **Vulkan**, rodando o renderer
> Vulkan nativo do PCSX2 (`GSDeviceVK`) sobre o driver **switch-nvk** (Mesa 25.0.7 NVK + WSI próprio para Tegra X1).
>
> **Status:** ✅✅ **RODANDO EM HARDWARE REAL** (Tegra X1, 2026-06-24). O `GSDeviceVK` cria o device no
> **NVK GM20B**, compila os shaders TFX em runtime (glslang), apresenta via WSI zero-copy e o FullscreenUI
> renderiza — tudo via NVK substituindo o deko3d. deko3d mantido como fallback (`USE_DEKO3D`).
> **Driver:** `D:\switch-nvk` (público) — Vulkan 1.3.305 / Mesa 25.0.7, WSI `VK_NN_vi_surface`.

### Validado em HW (log do Tegra X1)
```
Vulkan Graphics Driver Info:  Driver 25.0.7 · Vulkan 1.3.305 · Mesa 25.0.7 · NVK
  NVIDIA Tegra X1 (NVK GM20B)
[wsi-zc] zero-copy ENABLED (block-linear scanout, kind=0xfe)
```

### Build (verificado)
- `switch/build-docker.sh` (imagem `devkitpro/devkita64`) → `.nro` ~25 MB. Deploy: `switch/deploy.sh <ip>` (nxlink).
- O `.elf` contém: `vk_icdGetInstanceProcAddr`, `nvk_CreateInstance`/`nvk_physical_device_*`, `wsi_CreateViSurfaceNN`, glslang, `GSDeviceVK::*`.

### Os 4 gotchas que destravaram o HW (cada um custou um ciclo de deploy)
1. **`vkDestroyInstance` no bootstrap loaderless** — `vkGetInstanceProcAddr(NULL, …)` só resolve os *globais*; funcs instance-level retornam NULL. **Fix:** no bootstrap exigir só `vkCreateInstance`/`vkEnumerateInstanceExtensionProperties`; resolver o resto em `LoadVulkanInstanceFunctions` (com a instância).
2. **`vkEnumeratePhysicalDevices` = 0 GPUs** — duas causas: (a) sem `--whole-archive` o `drm_shim` (que sintetiza o GM20B via `drmGetDevices2`) não era puxado → **whole-archive no `libvulkan.a` + `--allow-multiple-definition`** (tolera as duplicatas Rust idênticas); (b) **`NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1`** — o NVK no Maxwell **recusa expor o device** sem essa env var. Setada no `main()` do Switch antes do Vulkan (espelha os smokes do switch-nvk).
3. **`XML_*` undefined** — Mesa driconf (`libxmlconfig`) precisa de **expat** → linkar `switch-libexpat`.
4. **`posix_memalign`/`lockf` multiple definition** — colidem com o `switch_libc_shim` do NVK → marcados **`weak`** em `common/Horizon/HorizonCompat.cpp`.

### Recursos no SD (obrigatórios em runtime — não vêm do repo)
- `sdmc:/switch/armsx2/resources/` ← conteúdo de `app/src/main/assets/resources/` (shaders GLSL fonte que o VK compila em runtime, fonts, GameIndex…).
- `sdmc:/switch/armsx2/resources/fullscreenui/` ← assets do FullscreenUI (`placeholder.png` etc.), do upstream PCSX2 `bin/resources/fullscreenui/` (não vendorizados nesta fork).

---

## 1. Resumo executivo

A grande sacada **não** é reescrever o backend deko3d como um backend NVK. É que **o renderer Vulkan completo e maduro do
PCSX2 (`GSDeviceVK`, ~11.900 LOC, mantido upstream) já está na árvore — apenas desligado no Switch**. O switch-nvk fornece
exatamente o que faltava para ligá-lo: um driver Vulkan 1.3 funcional + um WSI próprio, ambos já validados em hardware real
(Tegra X1) no projeto Dusklight.

Resultado: aposentamos ~2.900 linhas de código DK3D próprio e frágil, e ganhamos um renderer maduro praticamente "de graça".
**Não há renderer novo para escrever** — o trabalho é plumbing de build/link/loader/WSI, e o switch-nvk já resolveu cada uma
dessas peças.

### Por que isto é uma melhoria real sobre o deko3d

| Eixo | deko3d (DK3D) | Vulkan (GSDeviceVK) sobre NVK |
|---|---|---|
| **Compilação de shader** | **Sem compile em runtime** (`uam` é só build-time). Forçado a **um único über-shader TFX** (`tfx_fsh.glsl`) com branching dinâmico → mais lento e impreciso para muitas configs GS | **Compila cada permutação TFX em runtime** via glslang→SPIR-V (`VKShaderCache.cpp:21`), com cache em disco |
| **Manutenção** | ~2.918 LOC próprias a manter à mão | ~11.900 LOC mantidas **upstream** (bugfixes/features vêm de graça em rebases) |
| **Cobertura de features GS** | Reimplementar tudo à mão (DATE, primid, channel shuffle, HW blending…) | Já implementado e testado upstream |
| **Precisão** | Limitada pelo über-shader | Paridade com o PCSX2 desktop |

### Esforço estimado

Médio. Sem renderer novo. As peças são: build/link (chato mas resolvido), loader estático (patch pequeno),
WSI VI (pequeno-médio), seleção de renderer (pequeno), cache de shader (médio). Estimativa: **dias a ~2 semanas** para quem
conhece os dois lados.

---

## 2. Estado atual (referências de código)

### 2.1 Backends presentes
- **DK3D (deko3d)** — ativo no Switch.
  - `pcsx2/GS/Renderers/DK3D/` (GSDeviceDK.cpp 78 KB / ~2.266 LOC, GSTextureDK).
  - Pega o `nwindow` diretamente: `GSDeviceDK.cpp:18` `#include "common/Horizon/Horizon.h" // nwindowGetDefault()`.
  - Shaders GLSL → `uam` → `.dksh` em romfs: `switch/app/CMakeLists.txt:24-96`. Note: **um único `tfx_fsh.dksh`**.
- **Vulkan (`GSDeviceVK`)** — presente mas **desligado** no Switch.
  - `pcsx2/GS/Renderers/Vulkan/` (GSDeviceVK 222 KB, GSTextureVK, VKBuilders, VKLoader, VKShaderCache, VKStreamBuffer, VKSwapChain).
  - Compilado só sob `if(USE_VULKAN)`: `pcsx2/CMakeLists.txt:649-669`.

### 2.2 Gating de build
- `cmake/BuildParameters.cmake:26-29` → em `HORIZON`, `USE_VULKAN` é **OFF**; senão **ON**.
- `cmake/BuildParameters.cmake:258` → `USE_VULKAN` ⇒ define `ENABLE_VULKAN`.
- `pcsx2/CMakeLists.txt:879-896` → bloco `if(HORIZON)` adiciona Null + DK3D.
- `switch/app/CMakeLists.txt:21` → executável `armsx2` linka `deko3d`.

### 2.3 Seleção de renderer
- `switch/app/main.cpp:151` → força `Renderer = GSRendererType::DK3D`.
- `GS.cpp:83-124` `GetAPIForRenderer` → `VK → RenderAPI::Vulkan` (não gated por plataforma); `DK3D → RenderAPI::DK3D` (sob `#ifdef __SWITCH__`).
- `GS.cpp:151-155` `OpenGSDevice` → constrói `GSDeviceVK` sob `#ifdef ENABLE_VULKAN` (**não** dentro de `#ifdef __SWITCH__`).
- `GSUtil.cpp:201-238` `GetPreferredRenderer` → **sem ramo HORIZON** (cai no genérico).
- `GSRendererType` enum: `pcsx2/Config.h:271-282` (`VK = 14`, `DK3D = 18`).

### 2.4 Janela / present
- `HorizonHost.cpp:80-86` `Host::AcquireRenderWindow` → devolve `WindowInfo::Type::Surfaceless` (o DK3D ignora isso e pega o nwindow sozinho).
- `WindowInfo::Type` enum: `common/WindowInfo.h:12-20` (`Surfaceless, Win32, X11, Wayland, MacOS, Android`) — **sem tipo Switch/VI**.

### 2.5 Compilador de shader em runtime
- O backend VK usa **glslang** (não shaderc): `VKShaderCache.cpp:21` `#include "SPIRV/GlslangToSpv.h"`, `:115` `glslang::InitializeProcess()`.
- Fontes disponíveis: `3rdparty/glslang/` (build de fonte, portável), `3rdparty/vulkan/` (headers, inclui `include/vulkan/vulkan_vi.h`).
- Link no bloco VK: `pcsx2/CMakeLists.txt:671` `target_link_libraries(PCSX2_FLAGS INTERFACE vulkan-headers glslang)`.

---

## 3. O driver switch-nvk (o que ele entrega)

Repo `D:\switch-nvk`. Fatos relevantes (com referências):

| Item | Valor | Referência |
|---|---|---|
| Versão Vulkan no GM20B (Maxwell) | **1.3** (`< TURING_A` → 1.3) | `mesa-25/src/nouveau/vulkan/nvk_physical_device.c:73-95` |
| `VK_KHR_shader_draw_parameters` (única ext obrigatória do PCSX2) | sim | `nvk_physical_device.c:173, 369` |
| Features (geometryShader, dualSrcBlend, fragmentStoresAndAtomics, textureCompressionBC, samplerAnisotropy, wideLines, largePoints) | todas habilitadas em Maxwell | `nvk_physical_device.c:~309-369` |
| WSI / surface | `vkCreateViSurfaceNN(VkViSurfaceCreateInfoNN{ .window = nwindowGetDefault() })`; ext `VK_NN_vi_surface`; swapchain FIFO; **zero-copy validado em HW** | `winsys/wsi/wsi_common_switch.c:117-177`; `mesa-25/.../nvk_instance.c:63-64` |
| Linkagem | `libvulkan.a` **estático** + **bootstrap loaderless** (`vk_icdGetInstanceProcAddr` exportado) | `nvk_instance.c:253-257`; `winsys/nvk_loaderless_shim.c:39-56` |
| Shims do winsys (já dentro do `libvulkan.a` empacotado) | `drm_shim` (open/close/stat de `/dev/dri/renderD128`), `switch_libc_shim`, `nvk_loaderless_shim`, WSI | `winsys/*`, `package-nvk.sh` |

### Requisito do PCSX2 vs. oferta do NVK
PCSX2 VK pede **pouco**: Vulkan 1.1 (`GSDeviceVK.cpp:136`), 1 extensão obrigatória (`:105-107`), e features **consultadas-e-degradadas**
(`SelectDeviceFeatures` em `:471-486` — pega `available_features.X`, não exige). O NVK cobre tudo com folga. **Nenhum show-stopper.**

---

## 4. Arquitetura alvo

```
PCSX2 core (EE/VU/GS) → GSRendererHW
  → GSDeviceVK            (renderer Vulkan upstream, já na árvore)
    → glslang             (GLSL→SPIR-V em runtime; cache em disco)
    → libvulkan.a (NVK)   (Mesa 25.0.7 NVK + NAK, estático, loaderless)
      → wsi_common_switch (VK_NN_vi_surface, zero-copy block-linear)
        → libnx nwindow → VI compositor → tela
      → drm_shim          (emula /dev/dri/renderD128 sobre libnx nvGpu*)
```

---

## 5. Plano de implementação por arquivo

> Estratégia: **adicionar o caminho VK ao lado do DK3D** (não remover DK3D de cara). Mantemos o DK3D como fallback até o VK
> provar paridade; só então trocamos o default e, opcionalmente, removemos o DK3D.

### Fase 0 — Artefatos do switch-nvk (pré-requisito)
1. Buildar/obter `D:\switch-nvk\nvk-switch\lib\libvulkan.a` (via `package-nvk.sh`). Ele já faz MRI-merge de **tudo num único
   `.a`**: o ICD NVK (`libnvk.a`) + 18 archives de suporte (NAK, NIL, NIR, SPIR-V, mesa_util, `libnouveau_ws`, …) + os 4
   objetos do winsys (`drm_shim`, `switch_libc_shim`, `compat`, `nvk_loaderless_shim`).
2. **Não há `libdrm_nouveau` externo a linkar** — `libnouveau_ws.a` (winsys nouveau do Mesa) já está mesclado. A única
   dependência externa é a **libnx (`-lnx`)**, que o toolchain adiciona ao final (o `libvulkan.a` deve vir antes dela, igual ao
   `deko3d` hoje).
3. Expor o artefato ao build do ARMSX2 via `-DSWITCH_NVK_DIR=D:/switch-nvk` (default já apontando para lá em `switch/app/CMakeLists.txt`).

> **Build via Docker (recomendado).** Igual aos demais projetos: a imagem `devkitpro/devkita64` (Linux) evita o problema de
> temp-dir do gcc no Windows e mantém devkitA64/uam/portlibs reproduzíveis. Ver `switch/build-docker.sh`
> (`configure` / `build` / `build-only` / `shell`); monta o repo em `/armsx2` e o switch-nvk em `/switch-nvk:ro`.

**Atenção (verificar antes de codar):** o `package-nvk.sh` ocasionalmente gera um membro corrompido no `.a` lido via bind-mount
do Docker → falha só no link `--whole-archive` como `ld: file too short`. Diagnóstico: `nm libvulkan.a 2>&1 | grep "format not recognized"`;
correção: recopiar o `.o`, `ar r`, `ranlib`. (Heurística conhecida do switch-nvk.)

### Fase 1 — Build system (CMake)

**`cmake/BuildParameters.cmake:26-29`** — permitir VK no Switch (mantendo DK3D buildável):
```cmake
if(HORIZON)
    option(USE_VULKAN "Enable Vulkan GS renderer" ON)   # era OFF
    option(USE_DEKO3D "Enable deko3d GS renderer (fallback)" ON)
else()
    option(USE_VULKAN "Enable Vulkan GS renderer" ON)
endif()
```
> Isto já liga `ENABLE_VULKAN` via `cmake/BuildParameters.cmake:258`, e o bloco `if(USE_VULKAN)` em
> `pcsx2/CMakeLists.txt:649-669` passa a compilar os fontes VK no Switch automaticamente.

**`pcsx2/CMakeLists.txt:879-896`** — gatear o DK3D por `USE_DEKO3D` (em vez de incondicional em HORIZON), para podermos desligá-lo depois.

**`pcsx2/CMakeLists.txt` (bloco VK, ~671)** — garantir que `glslang` cross-compila para `aarch64-none-elf`. glslang é C++ portável;
adicionar `add_subdirectory(3rdparty/glslang)` ao caminho HORIZON (hoje em `cmake/SearchForStuff.cmake:169`, verificar se roda em HORIZON).

**`pcsx2/CMakeLists.txt`** — definir o platform-define do header VI **no Switch**:
```cmake
if(HORIZON AND USE_VULKAN)
    target_compile_definitions(PCSX2_FLAGS INTERFACE VK_USE_PLATFORM_VI_NN)
endif()
```
> Habilita `VkViSurfaceCreateInfoNN`/`vkCreateViSurfaceNN` de `3rdparty/vulkan/include/vulkan/vulkan_vi.h` (já presente).

**`switch/app/CMakeLists.txt`** — link do executável `armsx2`. Adicionar (sob `USE_VULKAN`):
```cmake
target_link_libraries(armsx2 PRIVATE
    -Wl,--start-group ${ARMSX2_CORE_LINK_TARGETS} PCSX2_FLAGS -Wl,--end-group)
if(USE_VULKAN)
    target_link_libraries(armsx2 PRIVATE
        # NVK estático (whole-archive p/ registrar o ICD + winsys). SEM drm_nouveau externo.
        -Wl,--whole-archive "${SWITCH_NVK_DIR}/nvk-switch/lib/libvulkan.a" -Wl,--no-whole-archive
        # bootstrap loaderless + shims de libc do winsys (símbolos __wrap_* vêm dentro do .a)
        -Wl,--wrap=vk_icdGetInstanceProcAddr
        -Wl,--wrap=open -Wl,--wrap=close -Wl,--wrap=stat -Wl,--wrap=lstat)
endif()
if(USE_DEKO3D)
    target_link_libraries(armsx2 PRIVATE deko3d)   # sempre antes do -lnx do toolchain
endif()
```
> As flags `--wrap` precisam estar na **linha de link final** do executável (afetam a resolução de símbolos do consumidor).
> Os `__wrap_*` vêm de `winsys/switch_libc_shim.c`/`nvk_loaderless_shim.c` (já dentro do `.a`).

### Fase 2 — Loader estático (`VKLoader.cpp`)

Hoje `Vulkan::LoadVulkanLibrary` (`:55`) faz `dlopen("libvulkan.so")`. No Switch não há `.so`. Adicionar ramo HORIZON que
bootstrapa direto do símbolo estático exportado pelo NVK:

```cpp
// VKLoader.cpp, topo de LoadVulkanLibrary()
#ifdef __SWITCH__
    // NVK é estático e loaderless: o ICD exporta vk_icdGetInstanceProcAddr.
    extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
        vk_icdGetInstanceProcAddr(VkInstance, const char*);
    vkGetInstanceProcAddr =
        reinterpret_cast<PFN_vkGetInstanceProcAddr>(&vk_icdGetInstanceProcAddr);
    // Carregar os "module entry points" (vkCreateInstance, vkEnumerateInstanceExtensionProperties, …)
    // via vkGetInstanceProcAddr(VK_NULL_HANDLE, name) em vez de GetSymbol(dlsym).
    #define VULKAN_MODULE_ENTRY_POINT(name, required) \
        name = reinterpret_cast<PFN_##name>(vkGetInstanceProcAddr(VK_NULL_HANDLE, #name)); \
        if (!name && required) { /* log + return false */ }
    #include "VKEntryPoints.inl"
    #undef VULKAN_MODULE_ENTRY_POINT
    return true;
#endif
```
> `LoadVulkanInstanceFunctions`/`LoadVulkanDeviceFunctions` (`:236-274`) já usam `vkGetInstanceProcAddr`/`vkGetDeviceProcAddr` e
> funcionam sem mudança, desde que `vkGetInstanceProcAddr` esteja setado.
> Também ajustar `IsVulkanLibraryLoaded()`/`UnloadVulkanLibrary()` para o caso estático (sempre "carregado", sem `dlclose`).

### Fase 3 — WSI (surface VI a partir do nwindow)

**`common/WindowInfo.h:12-20`** — adicionar tipo:
```cpp
enum class Type { Surfaceless, Win32, X11, Wayland, MacOS, Android, Vi /*Switch*/ };
```

**`HorizonHost.cpp:80-86`** `Host::AcquireRenderWindow` — passar a anunciar a janela VI (em vez de Surfaceless), quando o renderer
ativo for VK:
```cpp
WindowInfo wi;
wi.type = WindowInfo::Type::Vi;
wi.window_handle = nwindowGetDefault();   // libnx
// surface_width/height a partir de nwindowGetDimensions / 1280x720
return wi;
```
> Manter o caminho `Surfaceless` para quando o backend for DK3D/Null (ele pega o nwindow sozinho).

**`GSDeviceVK.cpp` `SelectInstanceExtensions` (:204-228)** — adicionar a ext de surface VI:
```cpp
#if defined(VK_USE_PLATFORM_VI_NN)
    if (wi.type == WindowInfo::Type::Vi && !SupportsExtension(VK_NN_VI_SURFACE_EXTENSION_NAME, true))
        return false;
#endif
```

**`VKSwapChain.cpp` `CreateVulkanSurface` (:39-150)** — adicionar o ramo VI antes do `return VK_NULL_HANDLE` final:
```cpp
#if defined(VK_USE_PLATFORM_VI_NN)
    if (wi->type == WindowInfo::Type::Vi)
    {
        VkViSurfaceCreateInfoNN ci = { VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN, nullptr, 0,
                                       wi->window_handle /* NWindow* */ };
        VkSurfaceKHR surface;
        VkResult res = vkCreateViSurfaceNN(instance, &ci, nullptr, &surface);
        if (res != VK_SUCCESS) { LOG_VULKAN_ERROR(res, "vkCreateViSurfaceNN failed: "); return VK_NULL_HANDLE; }
        return surface;
    }
#endif
```
> `DestroyVulkanSurface` (`:152-160`) já chama `vkDestroySurfaceKHR` genérico — sem mudança.
> Carregar `vkCreateViSurfaceNN` como instance entry point: adicionar a `VKEntryPoints.inl` sob `#ifdef VK_USE_PLATFORM_VI_NN`
> (`VULKAN_INSTANCE_ENTRY_POINT(vkCreateViSurfaceNN, false)`).

### Fase 4 — Seleção de renderer

**`switch/app/main.cpp:151`** — trocar o default forçado (atrás de um flag de config, para alternar fácil em teste):
```cpp
s_settings_interface->SetIntValue("EmuCore/GS", "Renderer",
    static_cast<int>(GSRendererType::VK));   // era DK3D
```

**`GSUtil.cpp:201-238`** `GetPreferredRenderer` — adicionar ramo HORIZON (para `Auto`):
```cpp
#elif defined(__SWITCH__)
    #if defined(ENABLE_VULKAN)
        preferred_renderer = GSRendererType::VK;
    #else
        preferred_renderer = GSRendererType::DK3D;
    #endif
```
> `GS.cpp:90-91` e `:151-155` já roteiam `VK → RenderAPI::Vulkan → GSDeviceVK`. Nada a mudar lá.

### Fase 5 — Cache de shader em disco

O glslang compila as permutações TFX em runtime → **hitches** na primeira vez. Mitigar com o `VKShaderCache` (já existe) apontando
para um caminho persistente no SD (ex.: `sdmc:/armsx2/cache/vk_pipelines/`). Pré-aquecer com um run de boot. Verificar a gravação
de arquivo no FsFs do libnx (sem `fcntl` locking; usar caminho simples). Confirmar onde `VKShaderCache` define o diretório e
plugar o path do Switch.

---

## 6. Riscos e mitigações

| Risco | Severidade | Mitigação |
|---|---|---|
| **Readbacks GPU→CPU sob carga** (PCSX2 lê VRAM p/ CLUT, etc.). switch-nvk só provou readback com `vkCmdFillBuffer` (smoke M2). | Alta | Testar cedo um caso com readback (jogo com CLUT). Validar o fence-cmdlist + flush L2 do `drm_shim` sob carga. |
| **glslang em runtime: RAM + hitches** | Média | Cache de pipeline em disco (Fase 5); pré-aquecimento; subir o stack da thread de compile (libnx). |
| **Maturidade do NVK sob estresse de emulador** (muitos pipelines/texturas vs. 1 jogo no Dusklight) | Média | Validação incremental (§7); ler **log completo** de cada run de HW (não grep-slice). |
| **Performance no GM20B** | Média | README já assume que performance não é o objetivo; VK ainda deve superar o über-shader DK3D em qualidade. |
| **`--wrap` de libc (open/close/stat) interferir no FS do app** | Baixa | Os wraps só redirecionam `/dev/dri/renderD128` e encaminham o resto; auditar I/O de arquivo do ARMSX2. |
| **geometry shader lento no Maxwell** (usado p/ `primitive_id`) | Baixa | PCSX2 prefere expansão por vertex quando possível; `primitive_id` é opcional (gated por `geometryShader`). |

---

## 7. Plano de validação (incremental — verificar pela TELA, não por log)

1. **Link/boot** — `armsx2.nro` linka com NVK e inicializa `GSDeviceVK::Create` sem fault (instância + device + swapchain criados). Logar adapter real (não confiar em `return true`).
2. **Primeiro frame** — limpar a tela para uma cor sólida via VK e ver na TV (paridade com o "blue clear" do switch-nvk).
3. **UI (ImGui/FullscreenUI)** — menu do PCSX2 renderizando sobre VK.
4. **BIOS do PS2** — README cita como full-speed; primeiro alvo real de geometria/textura.
5. **Jogo simples sem readback** (ex.: MegaMan Legacy Collection, citado no README).
6. **Jogo com CLUT/readback** — exercitar o caminho de coerência do `drm_shim`.
7. **Estabilidade** — cache de pipeline aquecido, troca de resolução, várias horas.

Workflow de HW: nxlink p/ logs ao vivo, Sphaira FTP p/ crash reports → `addr2line`. Eden (emulador) tolera null/uninit/TLS que o
Tegra real falha → **verificar sempre em HW**.

---

## 8. Checklist de implementação

- [ ] **Fase 0** — `libvulkan.a` + `libdrm_nouveau` do switch-nvk disponíveis; var `SWITCH_NVK_DIR`.
- [ ] **Fase 1** — `USE_VULKAN ON` em HORIZON; `USE_DEKO3D` opcional; glslang cross-compila; `VK_USE_PLATFORM_VI_NN`; flags de link (`--whole-archive` + `--wrap`).
- [ ] **Fase 2** — `VKLoader.cpp` bootstrap estático (`vk_icdGetInstanceProcAddr`).
- [ ] **Fase 3** — `WindowInfo::Type::Vi`; `HorizonHost::AcquireRenderWindow`; `SelectInstanceExtensions`; `CreateVulkanSurface`; `VKEntryPoints.inl` (`vkCreateViSurfaceNN`).
- [ ] **Fase 4** — `main.cpp:151` default VK; `GetPreferredRenderer` ramo HORIZON.
- [ ] **Fase 5** — `VKShaderCache` em `sdmc:/armsx2/cache/`.
- [ ] **Validação** — §7, passos 1→7.

---

## 9. Apêndice — Mapa de arquivos e linhas tocadas

| Arquivo | Linha(s) | Mudança |
|---|---|---|
| `cmake/BuildParameters.cmake` | 26-29 | `USE_VULKAN ON` no Switch; novo `USE_DEKO3D` |
| `pcsx2/CMakeLists.txt` | 649-669, 879-896 | gatear DK3D por `USE_DEKO3D`; `VK_USE_PLATFORM_VI_NN`; glslang em HORIZON |
| `switch/app/CMakeLists.txt` | 15-22 | link `libvulkan.a` (whole-archive) + `--wrap` + `drm_nouveau` |
| `pcsx2/GS/Renderers/Vulkan/VKLoader.cpp` | 55-228 | bootstrap estático no Switch |
| `common/WindowInfo.h` | 12-20 | `Type::Vi` |
| `switch/app/HorizonHost.cpp` | 80-86 | `AcquireRenderWindow` devolve janela VI |
| `pcsx2/GS/Renderers/Vulkan/GSDeviceVK.cpp` | 204-228 | ext `VK_NN_vi_surface` |
| `pcsx2/GS/Renderers/Vulkan/VKSwapChain.cpp` | 39-150 | ramo `vkCreateViSurfaceNN` |
| `pcsx2/GS/Renderers/Vulkan/VKEntryPoints.inl` | — | entry point `vkCreateViSurfaceNN` |
| `switch/app/main.cpp` | 151 | default → `GSRendererType::VK` |
| `pcsx2/GS/GSUtil.cpp` | 201-238 | `GetPreferredRenderer` ramo HORIZON |
| `pcsx2/GS/Renderers/Vulkan/VKShaderCache.cpp` | — | path de cache no SD |

### switch-nvk (referência, sem alteração)
| Arquivo | Linha(s) | Papel |
|---|---|---|
| `mesa-25/src/nouveau/vulkan/nvk_physical_device.c` | 73-95, 173, ~309-369 | versão Vulkan + features em Maxwell |
| `mesa-25/src/nouveau/vulkan/nvk_instance.c` | 63-64, 253-257 | ext `NN_vi_surface`; `vk_icdGetInstanceProcAddr` |
| `winsys/wsi/wsi_common_switch.c` | 117-177 | WSI `VK_NN_vi_surface`, swapchain, zero-copy |
| `winsys/nvk_loaderless_shim.c` | 39-56 | bootstrap loaderless (`--wrap`) |
| `winsys/switch_libc_shim.c`, `winsys/drm_shim.c` | — | shims libc + `/dev/dri/renderD128` |
| `package-nvk.sh` | — | gera `libvulkan.a` (MRI-merge) |
