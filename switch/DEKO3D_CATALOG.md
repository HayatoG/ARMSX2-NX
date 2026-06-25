# ARMSX2-NX — Catálogo do backend deko3D (DK3D)

> Inventário completo do trabalho feito com **deko3D** no port para Switch. Serve como referência do que o
> backend de fallback faz — e do que pode ser removido conforme o Vulkan/NVK (`GSDeviceVK`) vira o caminho
> único. Ver `switch/NVK_VULKAN_INTEGRATION.md` para a migração ao Vulkan.

## Visão geral
- **Arco:** 2026-06-17 → 2026-06-22 (~6 dias), **23 commits** no backend DK3D.
- **Código:** ~2.918 LOC escritas à mão — `GSDeviceDK.cpp` (2.266), `GSDeviceDK.h` (266), `GSTextureDK.cpp` (296), `GSTextureDK.h` (90).
- **Shaders:** 19 GLSL compilados com `uam` → `.dksh` em romfs (build-time; deko3d NÃO compila shader em runtime).
- **Localização:** `pcsx2/GS/Renderers/DK3D/` + integração em `switch/app/`, `common/Horizon/`, CMake.
- **Gating de build:** `USE_DEKO3D` → define `ENABLE_DK3D` (fallback; o padrão agora é Vulkan via `USE_VULKAN`).

## 1. Arquivos do backend
| Arquivo | Papel |
|---|---|
| `GSDeviceDK.cpp/.h` | Device deko3d: criação, command buffers, memblocks, pipelines, present, todos os passes de render |
| `GSTextureDK.cpp/.h` | Texturas/render targets deko3d: criação, upload, map/unmap, mipmaps, formatos |

## 2. Funcionalidades implementadas (método → o que faz)

### Infraestrutura do device
- `Create` / `CreateDeviceObjects` / `DestroyDeviceObjects` — bring-up do `DkDevice`, queues, command buffers
- `AcquireMemBlock` / `ReleaseMemBlock` / `DrainMemBlockPool` — pool de memblocks (evita recomputação constante)
- `StreamVertices` / `StreamIndices` / `StreamUniform` — ring de streaming de vértices/índices/uniforms
- `BeginFrameIfNeeded` / `AddCmdMemory` / `AddCmdMemoryThunk` — gestão de command memory por frame

### Apresentação (present)
- `BeginPresent` / `EndPresent` — present via nwindow + triple buffering, 2 frames simultâneos
- `RenderImGui` — overlay ImGui sobre o jogo
- `SetVSyncMode`, `ResizeWindow`, `CreateSurface` / `DestroySurface`, `HasSurface`, `UpdateWindow`

### Pipeline HW (GS → deko)
- `RenderHW` — o draw principal do GS HW renderer
- `SetupDATE` + `SetupPrimitiveTrackingDATE` — Destination Alpha Test (caminhos DATE1/2/3)
- `SendHWDraw` — emissão de draws com barriers (one_barrier / full_barrier)
- `LoadShaders` — carrega os `.dksh` pré-compilados do romfs
- Cache de `cb_vs` / `cb_ps` / selector e pipeline state entre draws
- `SetupSamplers` / `ClearSamplerCache`

### Conversões e pós-processamento
- `DoConvert` / `DoStretchRectImpl` / `CopyRect` / `PresentRect` / `StretchRect` — conversões e blits
- `DoMerge` (EXTBUF feedback), `DoInterlace`, `DoFXAA`, `DoShadeBoost`, `DoCAS` (sharpening)
- `UpdateCLUTTexture` / `ConvertToIndexedTexture` — CLUT e texturas indexadas (8-bit)
- `FilteredDownsampleTexture` — downsample de textura

### Texturas e readback
- `GSTextureDK::Create` / `Update` / `Map` / `Unmap` / `GenerateMipmap`, `LookupFormat`, `GetImageView`
- `UploadToImage` (staging em ring), `GenerateImageMipmaps`, `CommitClear`, `PushImage`
- `CreateDownloadTexture` / `ReadbackTexture` / `FlushReadback` — readback GPU→CPU (sem wait por readback)

### Profiling / debug
- `WriteGPUTimestamp` / `ReadGPUTimestamps` / `GetAndResetAccumulatedGPUTime` — tempos de GPU no OSD
- `PushDebugGroup` / `PopDebugGroup` / `InsertDebugMessage`, `SetGPUTimingEnabled`, `GetDriverInfo`

## 3. Shaders (19, GLSL → `.dksh` via uam)
`tfx_vsh`, `tfx_fsh` (TFX **über-shader único**), `convert_vsh`, `convert_fsh`, `convert_int_fsh`, `texture_fsh`,
`merge_fsh`, `interlace_fsh`, `shadeboost_fsh`, `fxaa_fsh`, `date_fsh`, `primid_init_fsh`, `clut_fsh`,
`convert_8i_fsh`, `downsample_fsh`, `yuv_fsh`, `cas_csh` (compute, FidelityFX inline), `imgui_vsh`, `imgui_fsh`.

## 4. Integração build/host
- `switch/app/CMakeLists.txt` — link `deko3d`, regra `uam` por shader, romfs, empacotamento `.nro` (gateado por `USE_DEKO3D`)
- `pcsx2/CMakeLists.txt` (bloco HORIZON) — adiciona DK3D + Null
- `switch/app/main.cpp` — (originalmente) default `Renderer = DK3D`, mount do romfs
- `common/Horizon/Horizon.h` — `nwindowGetDefault()` etc.
- `GS.cpp` / `GSUtil.cpp` — roteamento `GSRendererType::DK3D → RenderAPI::DK3D → GSDeviceDK`

## 5. Trabalho de performance/infra (commits dedicados)
`Limit VRAM usage to 768MB` · `Pool memblocks` · `Stage texture uploads into a ring` · `Cache pipeline state` ·
`Cache cb_vs/cb_ps/selector` · `Drop per-readback wait` · `Enable triple buffering` · `Allow 2 frames simultaneously`

## 6. Timeline git (23 commits)
```
ffaf0a06 Create basis for Deko3D backend          (2026-06-17, início)
8e0ff832 Test Deko3D shader paths
dc0f9d4f Implement basic texture and quad support
90460f4f Wire in basic present path
f89d303d Add hardware shaders for tfx
3533ee44 Implement FXAA
07b971cd Add support for download texture readback
d816e55a Implement shader convert depth/colour variants
2282bd84 Render ImGui overlay over game
2ba8f86f Enable mipmap generation
8c44bf7c Allow 2 frames simultaneously
a3a83429 Cache pipeline state
5392123f Enable fullscreen UI
f9bcba50 Read GPU frame times → OSD
3d3e4608 Stage texture uploads into a ring
8f636ffb Cache cb_vs/cb_ps/selector
cf481ecc Add corrective adaptive sharpening (CAS)
4da89c4f Implement CLUT and texture downsample
a7bfbf5f Implement EXTBUF feedback
9bd508d8 Add quick paths for DATE1/2/3
7ccb200b Drop per-readback wait
680ded05 Pool memblocks
9bf4dc60 Enable triple buffering + debug stats     (2026-06-22, fim)
```

## 7. Limitação estrutural (por que migrar pro Vulkan/NVK)
Todo o `tfx_fsh` é **um único über-shader** porque o deko3d não compila shader em runtime (`uam` é build-time).
Isso obriga a cobrir manualmente cada caso do GS (DATE, CLUT, EXTBUF, interlace, channel shuffle…) como um pass /
shader fixo — daí os ~2.900 LOC à mão. Consequências observadas em HW: **desempenho ruim e texturas que não
carregam** em vários jogos (o über-shader não cobre todas as combinações TFX). O `GSDeviceVK` resolve isso
especializando o shader TFX por configuração via glslang→SPIR-V em runtime — mais correto e mais rápido.

> **Status do projeto:** Vulkan/NVK é o renderer padrão e roda em HW real (ver `NVK_VULKAN_INTEGRATION.md`).
> O DK3D permanece compilável como fallback via `USE_DEKO3D=ON`; pode ser removido quando o Vulkan cobrir tudo.
