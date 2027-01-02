/* NVN on Vulkan, the drawing part (session 2; design: plan\phases\V1_vulkan.md). Included at the end of nvn_vk.c: it uses
 * that file's device (V), loader functions and error helpers. Render thread only.
 *
 * What is here: device features, a block allocator, the stream ring (guest memory -> one mapped buffer, at most one copy
 * of a range per batch), images and views made at first use from the front end's texture source, samplers, translated
 * stages -> SPIR-V (ssbu_glslang.dll, cached in ..\cache\vk\spv) -> pipelines made synchronously, state tracking with
 * dynamic state, dynamic rendering, clears, draws, buffer->texture and texture->texture copies, present by blit, the
 * screenshot of the window texture, fences. Anything else stops with its name (nvn_vk_missing).
 *
 * Debug: SSBU_VK_DEBUG=1 turns on the checks that stand in for the validation layer that is not installed (image used
 * after destroy, barrier inside a pass, a view of an image in an unexpected layout) and prints every new pipeline. */
#include <stdarg.h>
#include <math.h>
#include "tex_decode.h"
static int have_targets_live(void);

#define VKD(X) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindBufferMemory) X(vkMapMemory) \
    X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkBindImageMemory) X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateSampler) X(vkDestroySampler) \
    X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout) X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) \
    X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkResetDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) \
    X(vkCmdBeginRendering) X(vkCmdEndRendering) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdSetDepthBias) \
    X(vkCmdSetBlendConstants) X(vkCmdSetStencilCompareMask) X(vkCmdSetStencilWriteMask) X(vkCmdSetStencilReference) X(vkCmdSetLineWidth) X(vkCmdSetCullMode) X(vkCmdSetFrontFace) \
    X(vkCmdSetPrimitiveTopology) X(vkCmdSetDepthTestEnable) X(vkCmdSetDepthWriteEnable) X(vkCmdSetDepthCompareOp) X(vkCmdSetStencilTestEnable) X(vkCmdSetStencilOp) \
    X(vkCmdSetDepthBiasEnable) X(vkCmdSetPrimitiveRestartEnable) X(vkCmdSetRasterizerDiscardEnable) X(vkCmdBindVertexBuffers) X(vkCmdBindIndexBuffer) X(vkCmdDraw) X(vkCmdDrawIndexed) \
    X(vkCmdClearAttachments) X(vkCmdCopyBufferToImage) X(vkCmdCopyImageToBuffer) X(vkCmdBlitImage) X(vkCmdResolveImage) X(vkCmdClearDepthStencilImage) X(vkGetFenceStatus) \
    X(vkCreateComputePipelines) X(vkCmdDispatch) X(vkCreateQueryPool) X(vkDestroyQueryPool) X(vkCmdResetQueryPool) X(vkCmdWriteTimestamp) X(vkGetQueryPoolResults) X(vkCreatePipelineCache) X(vkGetPipelineCacheData) X(vkDestroyPipelineCache) X(vkCmdCopyBuffer)
#define X(n) static PFN_##n n;
VKD(X)
#undef X
static PFN_vkCmdSetVertexInputEXT vkCmdSetVertexInputEXT;
static PFN_vkCmdBindVertexBuffers2 vkCmdBindVertexBuffers2;  /* MAC2 / V_novids: the strides of the bindings without dynamic vertex input */
static PFN_vkCmdPushDescriptorSetKHR vkCmdPushDescriptorSetKHR;
static PFN_vkGetPhysicalDeviceFeatures2 vkGetPhysicalDeviceFeatures2;
static PFN_vkGetPhysicalDeviceFormatProperties vkGetPhysicalDeviceFormatProperties;
static PFN_vkGetPhysicalDeviceMemoryProperties vkGetPhysicalDeviceMemoryProperties;
static PFN_vkGetDeviceProcAddr vkGetDeviceProcAddr;
#define VKC(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) vk_fatal(#call, r_); } while (0)
static void ckpt_op(const char *what, uint64_t obj, int a, int b, int c);      /* PR #32, device loss report: a marker before a command that is not a draw */
#define CKPT_OP(what, obj, a, b, c) do { if (D.has_ckpt) ckpt_op(what, (uint64_t)(uintptr_t)(obj), (int)(a), (int)(b), (int)(c)); } while (0)

static struct {
    VkPhysicalDeviceFeatures2 f2; VkPhysicalDeviceVulkan11Features f11; VkPhysicalDeviceVulkan12Features f12; VkPhysicalDeviceVulkan13Features f13;
    VkPhysicalDeviceVertexInputDynamicStateFeaturesEXT vids; VkPhysicalDeviceCustomBorderColorFeaturesEXT cbc; VkPhysicalDeviceProvokingVertexFeaturesEXT pv;
    VkPhysicalDeviceIndexTypeUint8FeaturesEXT iu8; VkPhysicalDevicePrimitiveTopologyListRestartFeaturesEXT plr; VkPhysicalDeviceVertexAttributeDivisorFeaturesEXT vad;
    VkPhysicalDeviceExtendedDynamicState3FeaturesEXT eds3;
    VkPhysicalDeviceGraphicsPipelineLibraryFeaturesEXT gpl;
    VkPhysicalDeviceFaultFeaturesEXT fault;
#ifdef VK_KHR_portability_subset
    VkPhysicalDevicePortabilitySubsetFeaturesKHR port; int has_port;
#endif
    const char *exts[16]; uint32_t next;
    int has_vids, has_cbc, has_pv, has_iu8, has_plr, has_vad, has_push, has_eds3, debug;
    int has_gpl, ext_gpl, ext_so, has_fault, has_ckpt;
    VkPhysicalDeviceMemoryProperties mp;
} D;
static int g_no_bc;                                /* no BC textures on the GPU (or SSBU_VK_NO_BC=1): see bc_decode.comp's part below */
static int g_no_shadow_lod;                        /* MxIn.no_shadow_lod of every stage: the glslang lacks GL_EXT_texture_shadow_lod (glslang_probe) */
/* V_novids (2026-10-21): a GPU without VK_EXT_vertex_input_dynamic_state keeps its own pipeline list: its keys name a
 * vertex layout (nvk_vl_*), those of the other GPUs do not (the layout of pipes.bin and its keys are unchanged there).
 * macOS keeps the layout inside the key (MAC2) and its pipes.bin. */
#ifdef __APPLE__
#define VK_PIPES_NOVI "pipes.bin"
#define VK_VL_FILE "the keys themselves"
#else
#define VK_PIPES_NOVI "pipes_novi.bin"
#define VK_VL_FILE "vi_layouts.bin"
#endif
#define VK_PIPES_BIN (D.has_vids ? "pipes.bin" : VK_PIPES_NOVI)
static PFN_vkGetDeviceFaultInfoEXT vkGetDeviceFaultInfoEXT;
static PFN_vkCmdSetCheckpointNV vkCmdSetCheckpointNV;
static PFN_vkGetQueueCheckpointDataNV vkGetQueueCheckpointDataNV;
static void vkd_fail(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); printf("nvn_vk: FATAL: "); vprintf(fmt, ap); printf("\n"); va_end(ap); fflush(stdout); ExitProcess(6);
}
#define DBG_ASSERT(c, ...) do { if (D.debug && !(c)) vkd_fail(__VA_ARGS__); } while (0)
/* Session 11: the pipeline-library mode. SSBU_VK_GPL wins (0 = whole pipelines, the path before session 9; 1 = a library per
 * stage pair, a measurement mode; 2 = a library per stage + preparation + barrier); without it VK_GPL_DEFAULT. */
#ifndef VK_GPL_DEFAULT
#define VK_GPL_DEFAULT 2                           /* session 11: on by default where the driver has the extension (validation run s11v3 and the first-run table of V1_vulkan.md "Session 11"); -DVK_GPL_DEFAULT=0 or SSBU_VK_GPL=0 for the old path */
#endif
static int vk_gpl_mode(void) {
    static int m = -1;
    if (m < 0) {
        const char *e = getenv("SSBU_VK_GPL");
        m = e && e[0] ? atoi(e) : VK_GPL_DEFAULT;
        if (!(e && e[0]) && GetFileAttributesA("../cache/vk/no_stage_libraries.txt") != INVALID_FILE_ATTRIBUTES) {     /* nvn_vk_m4.c stagelib_ensure: the driver refused one */
            m = 0;
            printf("nvn_vk: ../cache/vk/no_stage_libraries.txt: this driver refused a stage library in an earlier run: whole pipelines\n");
        }
    }
    return m;
}

/* ---------------------------------------------------------------- device features */
static void vkd_device_info(VkDeviceCreateInfo *di, const VkExtensionProperties *dext, uint32_t ndext) {
    void **tail;
    vkGetPhysicalDeviceFeatures2 = vk_sym("vkGetPhysicalDeviceFeatures2");
    vkGetPhysicalDeviceFormatProperties = vk_sym("vkGetPhysicalDeviceFormatProperties");
    vkGetPhysicalDeviceMemoryProperties = vk_sym("vkGetPhysicalDeviceMemoryProperties");
    vkGetDeviceProcAddr = vk_sym("vkGetDeviceProcAddr");
    D.debug = getenv("SSBU_VK_DEBUG") && atoi(getenv("SSBU_VK_DEBUG"));
    D.f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2; D.f11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    D.f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES; D.f13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    D.f2.pNext = &D.f11; D.f11.pNext = &D.f12; D.f12.pNext = &D.f13; tail = &D.f13.pNext;
    D.exts[D.next++] = "VK_KHR_swapchain";
#define EXT(flag, name, st, stype) if (has_name(dext, ndext, name)) { D.flag = 1; D.exts[D.next++] = name; D.st.sType = stype; *tail = &D.st; tail = &D.st.pNext; }
    /* V_novids, TEST ONLY: SSBU_VK_TEST bit 512 = the device is taken as one without VK_EXT_vertex_input_dynamic_state
     * (an RX 550 / Polaris case on a GPU that has it): the extension is not enabled, the vertex layout goes into the key */
    if (getenv("SSBU_VK_TEST") && (atoi(getenv("SSBU_VK_TEST")) & 512)) printf("nvn_vk: TEST (SSBU_VK_TEST bit 512): VK_EXT_vertex_input_dynamic_state taken as missing\n");
    else { EXT(has_vids, "VK_EXT_vertex_input_dynamic_state", vids, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_INPUT_DYNAMIC_STATE_FEATURES_EXT) }
    EXT(has_cbc, "VK_EXT_custom_border_color", cbc, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT)
    EXT(has_pv, "VK_EXT_provoking_vertex", pv, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROVOKING_VERTEX_FEATURES_EXT)
    EXT(has_iu8, "VK_EXT_index_type_uint8", iu8, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_INDEX_TYPE_UINT8_FEATURES_EXT)
    EXT(has_plr, "VK_EXT_primitive_topology_list_restart", plr, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRIMITIVE_TOPOLOGY_LIST_RESTART_FEATURES_EXT)
    EXT(has_vad, "VK_EXT_vertex_attribute_divisor", vad, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_EXT)
    if (!(getenv("SSBU_VK_EDS3") && !atoi(getenv("SSBU_VK_EDS3")))) { EXT(has_eds3, "VK_EXT_extended_dynamic_state3", eds3, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTENDED_DYNAMIC_STATE_3_FEATURES_EXT) }
    /* session 9: graphics pipeline libraries (nvn_vk_m4.c "graphics pipeline libraries"): the stage pair is compiled at loading
     * without the pass formats, a draw only LINKS. SSBU_VK_GPL=1 turns it on (needs extended dynamic state 3 as well). */
    D.ext_gpl = has_name(dext, ndext, "VK_EXT_graphics_pipeline_library") && has_name(dext, ndext, "VK_KHR_pipeline_library"); D.ext_so = has_name(dext, ndext, "VK_EXT_shader_object");
    if (D.ext_gpl && vk_gpl_mode()) { D.exts[D.next++] = "VK_KHR_pipeline_library"; EXT(has_gpl, "VK_EXT_graphics_pipeline_library", gpl, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_GRAPHICS_PIPELINE_LIBRARY_FEATURES_EXT) }
    /* PR #32: a lost device says what it knows (vkd_lost_report): the fault (costs nothing until a loss) and, with
     * SSBU_VK_CHECKPOINTS=1, the last commands the GPU started and finished (a marker before most commands) */
    EXT(has_fault, "VK_EXT_device_fault", fault, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT)
#ifdef VK_KHR_portability_subset
    /* macOS (MoltenVK): a device that lists VK_KHR_portability_subset must have it enabled; its features (all the
     * supported ones enabled, as for the others) say what Metal cannot do. MAC4: the drawing code respects them. */
    EXT(has_port, "VK_KHR_portability_subset", port, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR)
#endif
#undef EXT
    if (getenv("SSBU_VK_CHECKPOINTS") && atoi(getenv("SSBU_VK_CHECKPOINTS")) && has_name(dext, ndext, "VK_NV_device_diagnostic_checkpoints")) { D.has_ckpt = 1; D.exts[D.next++] = "VK_NV_device_diagnostic_checkpoints"; }
    if (has_name(dext, ndext, "VK_KHR_push_descriptor") && !(getenv("SSBU_VK_PUSH") && !atoi(getenv("SSBU_VK_PUSH")))) { D.has_push = 1; D.exts[D.next++] = "VK_KHR_push_descriptor"; }
    vkGetPhysicalDeviceFeatures2(V.gpu, &D.f2);                    /* every supported feature of these structures is enabled */
    D.has_fault = D.has_fault && D.fault.deviceFault; D.fault.deviceFaultVendorBinary = VK_FALSE;
    D.has_vids = D.has_vids && D.vids.vertexInputDynamicState; D.has_cbc = D.has_cbc && D.cbc.customBorderColors && D.cbc.customBorderColorWithoutFormat;
    D.has_pv = D.has_pv && D.pv.provokingVertexLast; D.has_iu8 = D.has_iu8 && D.iu8.indexTypeUint8; D.has_plr = D.has_plr && D.plr.primitiveTopologyListRestart;
    /* session 4: blend / mask / polygon / multisample state out of the pipeline key, only when the GPU has ALL of these (else all stay in the key) */
    D.has_eds3 = D.has_eds3 && D.eds3.extendedDynamicState3ColorBlendEnable && D.eds3.extendedDynamicState3ColorBlendEquation && D.eds3.extendedDynamicState3ColorWriteMask && D.eds3.extendedDynamicState3PolygonMode &&
                 D.eds3.extendedDynamicState3AlphaToCoverageEnable && D.eds3.extendedDynamicState3SampleMask && (D.eds3.extendedDynamicState3DepthClampEnable || !D.f2.features.depthClamp);
    if (getenv("SSBU_VK_TEST") && (atoi(getenv("SSBU_VK_TEST")) & 1024)) D.has_eds3 = 0;      /* TEST ONLY: the device is taken as one without it (no pipeline libraries either) */
    printf("nvn_vk: extended dynamic state 3 (blend enable / equation / write mask, polygon mode, alpha to coverage, sample mask, depth clamp dynamic = not in the pipeline key): %s\n", D.has_eds3 ? "yes" : "no");
    D.has_gpl = D.has_gpl && D.gpl.graphicsPipelineLibrary && D.has_eds3 && D.has_vids;
    printf("nvn_vk: driver support for pipelines without a hold: VK_EXT_graphics_pipeline_library %s, VK_EXT_shader_object %s, extended dynamic state 3 (all seven states) %s, vertex input dynamic state %s | pipeline libraries in use: %s\n",
           D.ext_gpl ? "yes" : "NO", D.ext_so ? "yes" : "NO", D.has_eds3 ? "yes" : "NO", D.has_vids ? "yes" : "NO", D.has_gpl ? "YES" : "no");
    /* session 11: ONE line that says which path draws and why */
    {   const char *e = getenv("SSBU_VK_GPL");
        int m = vk_gpl_mode();
        printf("nvn_vk_path: %s: %s (SSBU_VK_GPL %s; default %d; SSBU_VK_GPL=0 is the switch back to whole pipelines)\n",
               D.has_gpl && m >= 2 ? "STAGE LIBRARIES + preparation + loading barrier (a draw links, nothing is compiled in a fight)" : D.has_gpl ? "PAIR LIBRARIES (SSBU_VK_GPL=1, a measurement mode)" : "WHOLE PIPELINES (made by the workers from the list of earlier runs; a first use can hold a frame)",
               !m ? (e ? "turned off by SSBU_VK_GPL=0" : "off by default in this build") : D.has_gpl ? (e ? "asked for by SSBU_VK_GPL" : "the default: the driver has VK_EXT_graphics_pipeline_library, extended dynamic state 3 and dynamic vertex input") :
               !D.ext_gpl ? "the driver has NO VK_EXT_graphics_pipeline_library: fallen back" : "the driver lacks extended dynamic state 3 or dynamic vertex input: fallen back", e ? e : "not set", VK_GPL_DEFAULT);
    }
#ifdef VK_KHR_portability_subset
    if (D.has_port)
        printf("nvn_vk: portability subset (MoltenVK): triangle fans %d, image view swizzle %d, format reinterpretation %d, events %d, point polygons %d, separate stencil ref %d, "
               "constant alpha blend %d, sampler LOD bias %d, mutable comparison samplers %d, 2D views of 3D images %d, vertex access beyond stride %d\n",
               (int)D.port.triangleFans, (int)D.port.imageViewFormatSwizzle, (int)D.port.imageViewFormatReinterpretation, (int)D.port.events, (int)D.port.pointPolygons,
               (int)D.port.separateStencilMaskRef, (int)D.port.constantAlphaColorBlendFactors, (int)D.port.samplerMipLodBias, (int)D.port.mutableComparisonSamplers,
               (int)D.port.imageView2DOn3DImage, (int)D.port.vertexAttributeAccessBeyondStride);
#endif
    if (!D.f13.dynamicRendering || !D.f13.synchronization2) vkd_fail("the device lacks dynamicRendering / synchronization2");
    /* MAC2 / V_novids (2026-10-21): every platform now draws without the extension (an RX 550 / Polaris on AMD's Windows
     * driver lacks it): the vertex layout is part of the pipeline (nvk_vi_pipe), the strides stay dynamic */
    if (!D.has_vids) printf("nvn_vk: no VK_EXT_vertex_input_dynamic_state: the vertex layout is part of the pipeline key, strides dynamic; instance divisors above 1: %s; "
                            "the pipeline list of this GPU is ../cache/vk/" VK_PIPES_NOVI " (layouts in " VK_VL_FILE ")\n",
                            D.has_vad && D.vad.vertexAttributeInstanceRateDivisor ? "yes (VK_EXT_vertex_attribute_divisor)" : "NO (a draw with one stops the game)");
    g_no_bc = !D.f2.features.textureCompressionBC || (getenv("SSBU_VK_NO_BC") && atoi(getenv("SSBU_VK_NO_BC")));
    if (g_no_bc) printf("nvn_vk: %s: BC textures are RGBA8 images, their blocks decoded on the GPU (bc_decode.comp)\n",
                        D.f2.features.textureCompressionBC ? "TEST (SSBU_VK_NO_BC=1)" : "no BC texture compression on this GPU");
    di->enabledExtensionCount = D.next; di->ppEnabledExtensionNames = D.exts; di->pNext = &D.f2;
    printf("nvn_vk: features: vertex input dynamic %d, custom border colour %d, provoking vertex last %d, 8-bit indices %d, list restart %d, ASTC %d, depth clamp %d, wide lines %d, robust buffers %d\n",
           D.has_vids, D.has_cbc, D.has_pv, D.has_iu8, D.has_plr, (int)D.f2.features.textureCompressionASTC_LDR, (int)D.f2.features.depthClamp, (int)D.f2.features.wideLines, (int)D.f2.features.robustBufferAccess);
}

/* ---------------------------------------------------------------- memory: 64 MB blocks per memory type and class, first fit */
typedef struct { int block; uint64_t off, size; void *map; VkDeviceMemory mem; } VMem;
typedef struct { VkDeviceMemory mem; uint64_t size; void *map; uint32_t type; int cls, nfree, used; struct { uint64_t off, size; } fr[512]; } VBlock;
static VBlock *g_blk[2048];
static int g_nblk;
static LONG64 g_mem_total, g_mem_leak;
static VMem vmem_alloc(VkMemoryRequirements rq, VkFlags want, int cls) {
    VMem m = {-1, 0, 0, NULL, NULL};
    uint32_t type = 32;
    for (uint32_t i = 0; i < D.mp.memoryTypeCount && type == 32; i++) if ((rq.memoryTypeBits >> i & 1) && (D.mp.memoryTypes[i].propertyFlags & want) == want) type = i;
    if (type == 32) vkd_fail("no memory type for flags 0x%x (bits 0x%x)", (unsigned)want, (unsigned)rq.memoryTypeBits);
    uint64_t al = rq.alignment < 256 ? 256 : rq.alignment;
    for (int pass = 0; pass < 2; pass++) {
        for (int b = 0; b < g_nblk; b++) {
            VBlock *k = g_blk[b];
            if (!k || k->type != type || k->cls != cls) continue;
            for (int i = 0; i < k->nfree; i++) {
                uint64_t start = (k->fr[i].off + al - 1) / al * al, end = k->fr[i].off + k->fr[i].size;
                if (start + rq.size > end) continue;
                uint64_t head = start - k->fr[i].off, tail = end - (start + rq.size);
                if (head && tail) { if (k->nfree == 512) continue; memmove(&k->fr[i + 2], &k->fr[i + 1], sizeof k->fr[0] * (size_t)(k->nfree - i - 1)); k->nfree++; k->fr[i].size = head; k->fr[i + 1].off = start + rq.size; k->fr[i + 1].size = tail; }
                else if (head) k->fr[i].size = head;
                else if (tail) { k->fr[i].off = start + rq.size; k->fr[i].size = tail; }
                else { memmove(&k->fr[i], &k->fr[i + 1], sizeof k->fr[0] * (size_t)(k->nfree - i - 1)); k->nfree--; }
                m.block = b; m.off = start; m.size = rq.size; m.mem = k->mem; m.map = k->map ? (uint8_t *)k->map + start : NULL; k->used++;
                return m;
            }
        }
        if (pass) break;
        int b = 0;
        while (b < g_nblk && g_blk[b]) b++;
        if (b == 2048) vkd_fail("out of memory blocks");
        VBlock *k = calloc(1, sizeof *k);
        VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        k->size = rq.size > (16u << 20) ? rq.size : (64u << 20); k->type = type; k->cls = rq.size > (16u << 20) ? 100 + b : cls;      /* large: a block of its own */
        ai.allocationSize = k->size; ai.memoryTypeIndex = type;
        VkResult r = vkAllocateMemory(V.device, &ai, NULL, &k->mem);
        if (r == VK_ERROR_OUT_OF_DEVICE_MEMORY) {        /* issue #49: a 2 GB laptop GPU filled its heap at the Press-A island load and died here; first give back blocks nobody is using, then try another heap */
            static int oom_log;
            int freed = 0;
            for (int b2 = 0; b2 < g_nblk; b2++) if (g_blk[b2] && g_blk[b2]->type == type && g_blk[b2]->used == 0 && g_blk[b2]->cls < 100) {
                vkFreeMemory(V.device, g_blk[b2]->mem, NULL); g_mem_total -= (LONG64)g_blk[b2]->size; free(g_blk[b2]); g_blk[b2] = NULL; freed++;
            }
            if (freed) { if (oom_log++ < 5) printf("nvn_vk: device memory full: freed %d unused blocks (%lld MB now allocated), retrying\n", freed, (long long)(g_mem_total >> 20)); r = vkAllocateMemory(V.device, &ai, NULL, &k->mem); }
            if (r == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
                uint32_t alt = 32;                       /* another heap than the one that filled: prefer host-visible (system memory) */
                for (uint32_t i = 0; i < D.mp.memoryTypeCount; i++) if ((rq.memoryTypeBits >> i & 1) && D.mp.memoryTypes[i].heapIndex != D.mp.memoryTypes[type].heapIndex && (D.mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) { alt = i; break; }
                if (alt == 32) for (uint32_t i = 0; i < D.mp.memoryTypeCount; i++) if ((rq.memoryTypeBits >> i & 1) && D.mp.memoryTypes[i].heapIndex != D.mp.memoryTypes[type].heapIndex) { alt = i; break; }
                if (alt != 32) {
                    if (oom_log++ < 5) printf("nvn_vk: device memory full (type %u heap): allocating %llu MB in memory type %u (heap %llu MB) instead\n", type, (unsigned long long)(k->size >> 20), alt, (unsigned long long)(D.mp.memoryHeaps[D.mp.memoryTypes[alt].heapIndex].size >> 20));
                    type = alt; k->type = alt; ai.memoryTypeIndex = alt;
                    r = vkAllocateMemory(V.device, &ai, NULL, &k->mem);
                }
            }
        }
        if (r != VK_SUCCESS) vkd_fail("vkAllocateMemory of %llu MB (type %u): %s; %lld MB allocated so far", (unsigned long long)(k->size >> 20), type, vk_result_name(r), (long long)(g_mem_total >> 20));
        if (D.mp.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) VKC(vkMapMemory(V.device, k->mem, 0, VK_WHOLE_SIZE, 0, &k->map));
        k->nfree = 1; k->fr[0].off = 0; k->fr[0].size = k->size;
        g_blk[b] = k; if (b == g_nblk) g_nblk++;
        g_mem_total += (LONG64)k->size;
        cls = k->cls;
    }
    vkd_fail("allocation of %llu bytes failed in a fresh block", (unsigned long long)rq.size);
    return m;
}
static void vmem_free(VMem m) {
    if (m.block < 0) return;
    VBlock *k = g_blk[m.block];
    if (--k->used == 0 && k->cls >= 100) { vkFreeMemory(V.device, k->mem, NULL); g_mem_total -= (LONG64)k->size; free(k); g_blk[m.block] = NULL; return; }
    int i = 0;
    while (i < k->nfree && k->fr[i].off < m.off) i++;
    if (i > 0 && k->fr[i - 1].off + k->fr[i - 1].size == m.off) { k->fr[i - 1].size += m.size; if (i < k->nfree && k->fr[i].off == m.off + m.size) { k->fr[i - 1].size += k->fr[i].size; memmove(&k->fr[i], &k->fr[i + 1], sizeof k->fr[0] * (size_t)(k->nfree - i - 1)); k->nfree--; } return; }
    if (i < k->nfree && k->fr[i].off == m.off + m.size) { k->fr[i].off = m.off; k->fr[i].size += m.size; return; }
    if (k->nfree == 512) { g_mem_leak += (LONG64)m.size; return; }
    memmove(&k->fr[i + 1], &k->fr[i], sizeof k->fr[0] * (size_t)(k->nfree - i)); k->nfree++;
    k->fr[i].off = m.off; k->fr[i].size = m.size;
}
static VkBuffer vbuf_new(uint64_t size, VkFlags usage, VMem *mem) {
    VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    VkBuffer b;
    VkMemoryRequirements rq;
    bi.size = size; bi.usage = usage; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VKC(vkCreateBuffer(V.device, &bi, NULL, &b));
    vkGetBufferMemoryRequirements(V.device, b, &rq);
    VkFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    {   /* Round "four players" (P3): SSBU_VK_BUFMEM (default 1, 0 = off) puts the buffers the GPU reads vertices
         * from (the stream ring) into a memory type that is DEVICE_LOCAL as well as host visible, when the device has one
         * whose heap is at least 2 GB (the whole video memory mapped; a 256 MB window is not enough for the ring). Without
         * it the first host-visible type is taken, which on a discrete GPU is system memory the GPU reads over the bus at
         * every draw. Nothing but 4-byte words per compute dispatch is read back from the ring by the CPU. */
        static int mode = -1;
        if (mode < 0) { const char *e = getenv("SSBU_VK_BUFMEM"); mode = e ? atoi(e) : 1; }      /* default 1 since run p15t_ica_bufmem / ica_final (state hash identical, 0 flashes, GPU 12.5 -> 9.7 ms); =0: as before */
        if (mode == 1 && (usage & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)) {
            VkFlags dl = want | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            for (uint32_t i = 0; i < D.mp.memoryTypeCount; i++)
                if ((rq.memoryTypeBits >> i & 1) && (D.mp.memoryTypes[i].propertyFlags & dl) == dl && D.mp.memoryHeaps[D.mp.memoryTypes[i].heapIndex].size >= (2ull << 30)) {
                    want = dl;
                    printf("nvn_vk: SSBU_VK_BUFMEM=1: a %llu MB buffer (usage 0x%x) in memory type %u (device local + host visible, heap %llu MB)\n", (unsigned long long)(size >> 20), (unsigned)usage, i,
                           (unsigned long long)(D.mp.memoryHeaps[D.mp.memoryTypes[i].heapIndex].size >> 20));
                    break;
                }
            if (want != dl) printf("nvn_vk: SSBU_VK_BUFMEM=1: no device-local host-visible memory type with a heap of 2 GB: a %llu MB buffer stays in system memory\n", (unsigned long long)(size >> 20));
        }
    }
    *mem = vmem_alloc(rq, want, 1);
    VKC(vkBindBufferMemory(V.device, b, mem->mem, mem->off));
    return b;
}

/* ---------------------------------------------------------------- command buffers in flight */
#define NSLOT 16                                   /* two frames of them (a busy island frame is 8-10 submissions) */
#define NPOOL 256                                  /* per command buffer. pass_begin hands the buffer to the GPU after 16, so only one pass can go beyond that */
/* Universal-layout descriptor sets are recycled across frames instead of being allocated (and their pools reset) every
 * frame. A slot's sets are reused only after slot_wait() has waited for that slot's fence, so no set can be rewritten
 * while a submitted command buffer still reads it. Pools keep the old generous descriptor counts (the driver rejected
 * exactly-sized small pools here), but after warm-up there is no per-draw vkAllocateDescriptorSets call at all. */
#define UB_BATCH 1
typedef struct { VkDescriptorPool pool[64]; int npool, ipool; VkDescriptorSet *set; int n, cap, head; } UBin;
static UBin g_ub[NSLOT][2];                         /* [0] g_udl[0] (buffers), [1] g_udl[1] (textures) */
static LONG64 g_ub_hit, g_ub_new;                   /* DRAWPROF: descriptor-set recycling */
typedef struct { VkCommandBuffer cmd; VkFence fence; VkDescriptorPool pool[NPOOL]; int npool, ipool, pending; uint32_t pool_bytes; uint64_t serial; LONG64 ts_frame; } Slot;
typedef struct VTex VTex;
static LONG64 g_pool_peak, g_pool_splits;
static struct {
    Slot slot[NSLOT]; int cur, recording; uint64_t serial, done;      /* serial: number of the last submission; done: every submission up to here has finished */
    VkCommandBuffer cmd;
    /* stream ring */
    VkBuffer ring; VMem ring_mem; uint64_t ring_pos, ring_size; uint32_t gen;
    struct { uint64_t addr, size, off, stamp; LONG64 wraps; uint32_t gen, kgen; } acache[8192];      /* stamp 0: this batch only */
    struct { uint64_t addr, size, off; LONG64 wraps; uint32_t gen, slot; uint8_t probe; int valid; } arlast; /* immediately repeated ring range */
    VkBuffer zero; VMem zero_mem;
    /* pass */
    int in_pass, pass_w, pass_h;
    int pass_rs; float pass_sx, pass_sy;           /* track O: the pass draws into scaled images (pass_w, pass_h are the images'; sx, sy = image / game) */
    int pass_layers;                               /* 1: slice attachments; >1: a layered pass (gl_Layer writes past slice 0), see target_layers_of */
    /* NVN state as left by the commands executed so far */
    TexPool *tpool; SamplerPool *spool;
    Prog *prog[6];
    Range ubo[6][16], ssbo[6][32], vbuf[32];
    uint64_t nvn_tex[6][32], c2[6][176];      /* c2: words 224.. = the draw's TEX.B candidates (bx_scan) */
    uint32_t tex_int[6], tex_sint[6];
    uint32_t vattr[32]; int nattr;
    struct { uint32_t stride, divisor; } vstream[32];
    uint64_t ds; uint32_t chanmask, sample_mask;
    int sref[2], svmask[2], swmask[2];
    float alpha_ref; int alpha_func;
    uint8_t blend[8][8], blend_on, logic, poly[4], ms[24];
    float viewport[4], drange[2], blendc[4], point_size, line_width, polyoff[3];
    int scissor[4], have_viewport, have_scissor, rast_discard, depth_clamp, restart, render_off;
    int ncol; TargetRef col[8], depth; int have_targets;
    int32_t pk_cfmt[8], pk_dfmt; uint8_t pk_ncolor, pk_samples; int pk_valid;   /* pkey_targets cache for the live pass (pass_begin computes it once) */
    int64_t row_stride, image_stride;
    int dyn_dirty, vi_dirty, dyn3_dirty, dyn3_samples;      /* dyn3: the extended-dynamic-state-3 group (blend, masks, polygon mode, multisample) */
    void *pipe_bound;
    LONG64 frame_draws, frame_skipped, frame_clears, pipelines, modules, uploads, upload_bytes, images, images_live, views, ring_wraps, feedback, flushes, sets;
    LONG64 sets_reused, tset_collisions, dummy_kind;
    LONG64 dispatches, cb_bytes, cb_syncs, cb_draws, cb_made, cb_waits, cb_wait_ticks, cb_guest_words, cb_conflict_words, readbacks;
} R;

static void probe_pass(void);
static void bc_rt_flush(void);
static Tex *g_el_pend[4]; static int g_el_npend;      /* early landing: targets of the open pass the game will read back */
static void el_record(void);
static void el_target(Tex *t);
/* Graphics-stage SSBO writes (2026-12-16 barrier audit): a vertex/fragment stage that writes a storage buffer
 * (671 fragment variants in the prepared cache, the occlusion-flag writers; no vertex writers) used to be bound the
 * ring copy like a reader, so its writes vanished with the ring slot. OpenGL binds a kept CBuf instead and copies it
 * back to guest memory. draw_prepare now binds a compute buffer for written slots; this flag defers the visibility
 * barrier to the next pass end or draw prepare, after the writing draw. SSBU_VK_FSW=0 restores the ring binding. */
static int g_fsw_pending, g_fsw_draws;
static int fsw_on(void) { static int on = -1; if (on < 0) on = !(getenv("SSBU_VK_FSW") && !atoi(getenv("SSBU_VK_FSW"))); return on; }
static void fsw_flush(void) {
    if (!g_fsw_pending) return;
    g_fsw_pending = 0;
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(R.cmd, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
}
/* SSBU_VK_PASSWHY=1 (test): which line of this file ends the passes, counted for the small passes (both sides at most 4
 * pixels: the 2x2 pass took half of the island's GPU time in 68 pieces a frame) and for the others; the top lines at exit */
static int g_pe_on = -1;
static LONG64 g_pe_n[2][8192], g_pe_tgt[2], g_pe_same;
static void pass_end_at(int line) {
    fsw_flush();        /* a writing draw's SSBO writes are visible to whatever follows the pass (dispatches, copies, the host through a landing) */
    if (!R.in_pass) return;
    if (g_pe_on < 0) g_pe_on = getenv("SSBU_VK_PASSWHY") && atoi(getenv("SSBU_VK_PASSWHY"));
    if (g_pe_on && line > 0 && line < 8192) g_pe_n[R.pass_w <= 4 && R.pass_h <= 4 ? 0 : 1][line]++;
    vkCmdEndRendering(R.cmd); R.in_pass = 0; R.pk_valid = 0; R.vi_dirty = 1; CKPT_OP("pass end (w, h)", 0, R.pass_w, R.pass_h, 0); probe_pass(); bc_rt_flush(); if (g_el_npend) el_record();
}
#define pass_end() pass_end_at(__LINE__)
static void pass_why_report(void) {
    if (g_pe_on <= 0) return;
    printf("nvn_vk_passwhy: SetRenderTargets that ended a pass: %lld with the same textures (other view bytes), %lld with other textures; %lld kept the pass (the same targets again)\n", (long long)g_pe_tgt[0], (long long)g_pe_tgt[1], (long long)g_pe_same);
    for (int k = 0; k < 2; k++) {
        printf("nvn_vk_passwhy: %s passes ended at (line of nvn_vk_draw.c: times):", k ? "other" : "SMALL (<= 4x4)");
        for (int r = 0; r < 12; r++) { int best = 0; for (int i = 1; i < 8192; i++) if (g_pe_n[k][i] > g_pe_n[k][best]) best = i; if (!g_pe_n[k][best]) break; printf(" %d: %lld", best, (long long)g_pe_n[k][best]); g_pe_n[k][best] = 0; }
        printf("\n");
    }
}
static LONG64 g_tm[12];                          /* ticks: 0 wait for a submission, 1 copy-back, 2 dispatch, 3 batch replay, 4 present, 5 pipelines, 6 modules, 7 copy-back wait at batch start, 8 draw preparation */
static LONG64 tk(void) { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
/* Session 5, SSBU_VK_GPUTIME=1: two timestamp queries per command buffer (written at its first and after its last command),
 * read when the buffer has finished; "nvn_vk_gpu:" line every 300 frames. The span of a buffer includes the time the GPU
 * gave to other processes while it ran. */
static int g_ts_on = -1;
static VkQueryPool g_ts_pool;
static double g_ts_ns;
static LONG64 g_ts_n;
/* Session 9: the same per FRAME (the frame a buffer was recorded for), with the time between two presents and whether the frame
 * was a battle frame (compute dispatches and more than 120 draws): median / p99 of the battle frames at exit ("nvn_vk_gpu_fight:"). */
#define FRSTAT_N 40000
static float g_fr_gpu[FRSTAT_N], g_fr_wall[FRSTAT_N];
static uint8_t g_fr_fight[FRSTAT_N];
static LONG64 g_cur_frame, g_battle_frames;
/* Round 16 (P3 section 15), all test / switch code:
 * SSBU_VK_PASSTIME=1 (with SSBU_VK_GPUTIME=1): a timestamp at the start of every pass (and of every run of compute
 *   dispatches, and of the present blit); the time to the next mark of the same command buffer is that segment's GPU time.
 *   Summed per kind of pass over the frames with fighters: "nvn_vk_pass:" lines at exit.
 * SSBU_VK_SPLIT=<n>: optionally submit at the first pass change after n draws, so the GPU works on the frame's first
 *   passes while the render thread still records the rest. 0 disables draw-count-triggered splits; mandatory submits
 *   for sync, ring wraps, and resource visibility still apply.
 * "nvn_vk_timeline:" line (every 300 frames, frames with fighters): when, after the start of the batch replay, the first
 *   and the last submission of the frame were made, when the present job began, and the game's waits for a fence. */
#define PT_MAX 96
#define PT_KINDS 64
typedef struct { int w, h, ncol, cf, depth, win, what; } PtKind;      /* what: 0 pass, 1 compute dispatches, 2 present blit */
static int g_pt_on = -1, g_pt_nkind, g_split = -1;
static VkQueryPool g_pt_pool;
static PtKind g_pt_kind[PT_KINDS];
static double g_pt_ns[PT_KINDS];
static LONG64 g_pt_cnt[PT_KINDS], g_pt_draws[PT_KINDS], g_pt_frames, g_cmd_draws, g_splits;
static struct { int n, fight, last_what; uint8_t kind[PT_MAX]; LONG64 d0; } g_pt_slot[NSLOT];
/* Round 16, the owner's "something in our shaders": every frame with fighters in which a pipeline (a program pair in a
 * pass signature) is drawn for the FIRST time is counted with what that cost; SSBU_VK_FIRSTLOG=1 prints a line per such
 * frame ("nvn_vk_first:"); the sums are printed at exit in any case. linked = made at this draw by a link of ready stage
 * libraries; made = compiled at the draw or waited for; newsig = the pass signature (render-target formats) was new. */
static LONG64 g_fu_fr_n, g_fu_fr_linked, g_fu_fr_made, g_fu_fr_tk, g_fu_fr_newsig;
static LONG64 g_fu_frames, g_fu_total, g_fu_linked, g_fu_made, g_fu_newsig, g_fu_tk, g_fu_slow, g_fu_fight_frames, g_fu_fight_slow, g_fu_slow_tex;
/* Draw-count splitting reduced GPU wait on the 2026-12-14 720p profile. On the RTX 3070 at 2560x1440 / scale 1.5,
 * the 2026-12-28 route replay showed lower busy-fight draw preparation with splitting disabled (about 13.6 vs
 * 14.7-16.1 ms/frame) and about half as many submissions (5.2 vs 11.3-11.9); the scenes were not frame-matched and
 * GPU wait was similar. Default NVIDIA to the lower CPU overhead; retain 250 elsewhere until measured there. The
 * override remains available for both. 0 disables only draw-count-triggered splits; non-NVIDIA behavior is unchanged. */
#define VK_SPLIT_DEFAULT 250
/* NVIDIA, 2027-01-02: off since 2026-12-28, when the game's read-backs (EARLY LANDING) hid the gain. With nothing submitted
 * before the replay ended, replay and GPU ran one after the other: ~14 + 12 ms a frame on the island. One run, 4,400 draws a
 * frame: 150 draws 40.9 fps, 300 39.8, 600 35.3, 1000 34.8. */
#define VK_SPLIT_NV 150
static LONG64 g_tl_t0, g_tl_first, g_tl_last, g_tl_sum[8], g_tl_n;      /* sums: 0 first submission, 1 last submission, 2 present job, 3 fence waits (count), 4 fence wait ticks, 5 end of a fence wait after the batch start */
static void slot_wait(Slot *s) {
    if (!s->pending) return;
    LONG64 t0 = tk();
    /* a CPU device (lavapipe) draws on the processor: an island frame while the workers compiled took over 20 s (WSL, 2026-11-03) */
    const int secs = V.props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? 300 : 20;
    VkResult r = vkWaitForFences(V.device, 1, &s->fence, VK_TRUE, (uint64_t)secs * 1000000000ull);
    g_tm[0] += tk() - t0;
    if (r != VK_SUCCESS) vkd_fail("a submitted command buffer did not finish within %d s (%s): the GPU is stuck or the device is lost", secs, vk_result_name(r));
    VKC(vkResetFences(V.device, 1, &s->fence));
    if (g_ts_on > 0) {                             /* SSBU_VK_GPUTIME=1: the GPU's own clock at the first and the last command of this buffer */
        uint64_t ts[2] = {0, 0};
        if (vkGetQueryPoolResults(V.device, g_ts_pool, (uint32_t)(s - R.slot) * 2, 2, sizeof ts, ts, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && ts[1] >= ts[0]) { double ns = (double)(ts[1] - ts[0]) * (double)V.props.limits.timestampPeriod; g_ts_ns += ns; g_ts_n++; if (s->ts_frame >= 0 && s->ts_frame < FRSTAT_N) g_fr_gpu[s->ts_frame] += (float)(ns / 1e6); }
        int si = (int)(s - R.slot);
        if (g_pt_on > 0 && g_pt_slot[si].n) {      /* SSBU_VK_PASSTIME: the segments of this command buffer */
            static uint64_t pt[PT_MAX];
            int n = g_pt_slot[si].n;
            if (ts[1] && vkGetQueryPoolResults(V.device, g_pt_pool, (uint32_t)si * PT_MAX, (uint32_t)n, sizeof pt[0] * (size_t)n, pt, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && g_pt_slot[si].fight)
                for (int i = 0; i < n; i++) {
                    uint64_t end = i + 1 < n ? pt[i + 1] : ts[1];
                    if (end >= pt[i]) { g_pt_ns[g_pt_slot[si].kind[i]] += (double)(end - pt[i]) * (double)V.props.limits.timestampPeriod; g_pt_cnt[g_pt_slot[si].kind[i]]++; }
                }
            g_pt_slot[si].n = 0;
        }
    }
    s->pending = 0;
    if (s->serial > R.done) R.done = s->serial;
}
static void garbage_collect(void);
/* A slot's descriptor sets remain valid until that slot's fence is waited and its pools reset. */
static uint64_t g_tset_gen[NSLOT] = {[0 ... NSLOT - 1] = 1};
static uint64_t g_cmd_epoch = 1;   /* bumped by cmd_begin: validates same-command-buffer bind caches across slot reuse */
static int g_tset_used[NSLOT], g_tset_list_used[NSLOT];
static int g_bset_used[NSLOT], g_bset_list_used[NSLOT];   /* set 0's cache (g_bset, below), reset with the pools in cmd_begin */
static void cmd_begin(void) {
    if (R.recording) return;
    R.cur = (R.cur + 1) % NSLOT;
    Slot *s = &R.slot[R.cur];
    slot_wait(s);
    g_ub[R.cur][0].head = g_ub[R.cur][1].head = 0;   /* the fence above makes every set of this slot reusable */
    for (int i = 0; i < s->npool; i++) VKC(vkResetDescriptorPool(V.device, s->pool[i], 0));
    g_tset_gen[R.cur]++; g_tset_used[R.cur] = 0; g_tset_list_used[R.cur] = 0; g_bset_used[R.cur] = 0; g_bset_list_used[R.cur] = 0;
    s->ipool = 0; s->pool_bytes = 0;
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VKC(vkResetCommandBuffer(s->cmd, 0));
    VKC(vkBeginCommandBuffer(s->cmd, &bi));
    R.cmd = s->cmd; R.recording = 1; R.in_pass = 0; R.pk_valid = 0; R.pipe_bound = NULL; R.dyn_dirty = R.vi_dirty = 1; g_cmd_epoch++;
    if (g_ts_on < 0) {
        g_ts_on = getenv("SSBU_VK_GPUTIME") && atoi(getenv("SSBU_VK_GPUTIME")) && V.props.limits.timestampComputeAndGraphics;
        if (g_ts_on) { VkQueryPoolCreateInfo qi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO}; qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = NSLOT * 2; VKC(vkCreateQueryPool(V.device, &qi, NULL, &g_ts_pool)); }
    }
    s->ts_frame = g_cur_frame;
    if (g_ts_on > 0) { vkCmdResetQueryPool(s->cmd, g_ts_pool, (uint32_t)R.cur * 2, 2); vkCmdWriteTimestamp(s->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g_ts_pool, (uint32_t)R.cur * 2); }
    if (g_pt_on < 0) {
        g_pt_on = g_ts_on > 0 && getenv("SSBU_VK_PASSTIME") && atoi(getenv("SSBU_VK_PASSTIME"));
        if (g_pt_on) { VkQueryPoolCreateInfo qi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO}; qi.queryType = VK_QUERY_TYPE_TIMESTAMP; qi.queryCount = NSLOT * PT_MAX; VKC(vkCreateQueryPool(V.device, &qi, NULL, &g_pt_pool)); }
    }
    if (g_pt_on > 0) { vkCmdResetQueryPool(s->cmd, g_pt_pool, (uint32_t)R.cur * PT_MAX, PT_MAX); g_pt_slot[R.cur].n = 0; g_pt_slot[R.cur].last_what = -1; }
    g_cmd_draws = 0;
    garbage_collect();
}
static volatile LONG g_in_fight;
/* SSBU_VK_PASSTIME: a mark in the command buffer being recorded (see the comment at PT_MAX). */
static void pt_mark(int w, int h, int ncol, int cf, int depth, int win, int what) {
    if (g_pt_on <= 0 || !R.recording) return;
    int si = R.cur, k;
    if (g_pt_slot[si].n) g_pt_draws[g_pt_slot[si].kind[g_pt_slot[si].n - 1]] += g_cmd_draws - g_pt_slot[si].d0;
    g_pt_slot[si].d0 = g_cmd_draws;
    if (g_pt_slot[si].n == PT_MAX) return;
    for (k = 0; k < g_pt_nkind; k++) { PtKind *q = &g_pt_kind[k]; if (q->w == w && q->h == h && q->ncol == ncol && q->cf == cf && q->depth == depth && q->win == win && q->what == what) break; }
    if (k == g_pt_nkind) { if (k == PT_KINDS) k = PT_KINDS - 1; else { PtKind q = {w, h, ncol, cf, depth, win, what}; g_pt_kind[k] = q; g_pt_nkind++; } }
    vkCmdWriteTimestamp(R.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_pt_pool, (uint32_t)(si * PT_MAX + g_pt_slot[si].n));
    g_pt_slot[si].kind[g_pt_slot[si].n++] = (uint8_t)k; g_pt_slot[si].fight = g_in_fight; g_pt_slot[si].last_what = what;
}
/* Ends the command buffer being recorded and gives it to the queue. Returns its number (the last one when nothing was recorded). */
static uint64_t cmd_submit(VkSemaphore wait, VkSemaphore signal) {
    if (!R.recording) { if (!wait && !signal) return R.serial; cmd_begin(); }
    pass_end();
    Slot *s = &R.slot[R.cur];
    if (g_ts_on > 0) vkCmdWriteTimestamp(s->cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_ts_pool, (uint32_t)R.cur * 2 + 1);
    if (g_pt_on > 0 && g_pt_slot[R.cur].n) g_pt_draws[g_pt_slot[R.cur].kind[g_pt_slot[R.cur].n - 1]] += g_cmd_draws - g_pt_slot[R.cur].d0;
    if (g_tl_t0) { LONG64 now = tk(); if (!g_tl_first) g_tl_first = now; g_tl_last = now; }
    CKPT_OP("end of the command buffer (submission)", 0, (int)(R.serial + 1), 0, 0);
    VKC(vkEndCommandBuffer(s->cmd));
    VkFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo sb = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    if (wait) { sb.waitSemaphoreCount = 1; sb.pWaitSemaphores = &wait; sb.pWaitDstStageMask = &stage; }
    if (signal) { sb.signalSemaphoreCount = 1; sb.pSignalSemaphores = &signal; }
    sb.commandBufferCount = 1; sb.pCommandBuffers = &s->cmd;
    VKC(vkQueueSubmit(V.queue, 1, &sb, s->fence));
    s->pending = 1; s->serial = ++R.serial;
    R.recording = 0; R.cmd = NULL; R.flushes++;
    return R.serial;
}
static void cmd_wait_all(void) { cmd_submit(NULL, NULL); for (int i = 0; i < NSLOT; i++) slot_wait(&R.slot[i]); R.done = R.serial; }

/* ---------------------------------------------------------------- stream ring */
#define RING_ALIGN 256
static void cb_ring_wrap(void);
/* A draw (or dispatch) collects its ranges one by one, and many are hits: offsets of bytes copied long ago, anywhere in the
 * ring. When a later range (or a texture upload in pass_begin) wraps the ring, the offsets collected before it are dead: the
 * copies after the wrap overwrite those bytes before the GPU reads them, and the object is drawn black or exploded for one
 * frame (2027-01-02). The ranges are then collected again. SSBU_VK_RINGREDO=0: as before (A/B). */
static LONG64 g_ring_redo;                         /* draws and dispatches whose ranges were collected again */
static int ring_redo_on(void) { static int on = -1; if (on < 0) { const char *e = getenv("SSBU_VK_RINGREDO"); on = !(e && !atoi(e)); } return on; }
static struct { uint64_t addr, size, align; struct BufRef_ *out; } g_draw_ib;      /* the index range of the draw being prepared (out NULL: none) */
static uint64_t ring_raw(const void *p, uint64_t n) {
    R.ring_pos = (R.ring_pos + RING_ALIGN - 1) & ~(uint64_t)(RING_ALIGN - 1);
    if (n > R.ring_size / 4) vkd_fail("a range of %llu bytes does not fit the stream ring (%llu MB)", (unsigned long long)n, (unsigned long long)(R.ring_size >> 20));
    if (R.ring_pos + n > R.ring_size) { cmd_wait_all(); cb_ring_wrap(); R.ring_pos = 0; R.gen++; R.ring_wraps++; }     /* everything that reads the ring has finished */
    uint64_t off = R.ring_pos;
    if (p) memcpy((uint8_t *)R.ring_mem.map + off, p, (size_t)n);
    R.ring_pos += n;
    return off;
}
/* R.c2[s] (1408 bytes: texture sizes, TEX.B candidates) went into the ring at every draw of every stage: ~15 MB a frame of
 * the 70-Mii title's ~60, whose ring then wrapped (a wait for the whole GPU) every 4.6 frames. The copy made last is used
 * again while its words are the same; ring bytes stay as written until the ring wraps. */
static uint64_t g_c2_last[6][176], g_c2_off[6];
static LONG64 g_c2_wraps[6] = {-1, -1, -1, -1, -1, -1};
/* The version is bumped by the only writers of R.c2[s] (the texture-size words in the SETUNIFORM replay and
 * bx_scan's candidate words) when they actually change a word, so the common case need not memcmp 1408 bytes
 * at every draw. A version mismatch still falls back to the memcmp: identical bytes adopt the new version. */
static uint32_t g_c2_ver[6] = {1, 1, 1, 1, 1, 1}, g_c2_seen[6];
static uint64_t c2_ring(int s) {
    if (g_c2_wraps[s] == R.ring_wraps && g_c2_seen[s] == g_c2_ver[s]) return g_c2_off[s];
    if (g_c2_wraps[s] == R.ring_wraps && !memcmp(g_c2_last[s], R.c2[s], sizeof R.c2[s])) { g_c2_seen[s] = g_c2_ver[s]; return g_c2_off[s]; }
    uint64_t off = ring_raw(R.c2[s], sizeof R.c2[s]);
    memcpy(g_c2_last[s], R.c2[s], sizeof R.c2[s]); g_c2_off[s] = off; g_c2_wraps[s] = R.ring_wraps; g_c2_seen[s] = g_c2_ver[s];
    return off;
}
static int g_dprof;                                /* SSBU_VK_DRAWPROF (draw_prepare): also the stream ring's part of it */
static LONG64 g_dprof_snap, g_dprof_copy, g_dprof_bytes, g_dprof_hits, g_dprof_puts, g_dprof_fast;
/* SSBU_VK_DRAWPROF's second line: sub-parts inside draw_prepare's parts (same 20000-draw window). The timers are nested
 * inside the parts' own marks, so they do not double count; a sub-part reads 0 only when its part is 0 too. */
enum { DPP_TEXT_BX, DPP_TEXT_RES, DPP_BUF_REF, DPP_RING_PUT, DPP_CB_ASM, DPP_PASS_TGT, DPP_PASS_GET, DPP_PASS_BEGIN,
       DPP_DESC_S0ALLOC, DPP_DESC_S0WRITE, DPP_DESC_S0SEND, DPP_DESC_S1LOOK, DPP_DESC_S1SEND, DPP_VBUF,
       DPP_PB_PRE, DPP_PB_VTGET, DPP_PB_ALIAS, DPP_PB_VIEW, DPP_PB_REST, DPP_PB_BEGIN, DPP_N };
static LONG64 g_dpp[DPP_N], g_dpp_t0, g_pb_passes;   /* g_pb_passes: DRAWPROF count of passes begun (pass_begin's own sub-timers below use a local clock, pb0, so the per-draw DPP_PASS_BEGIN mark is undisturbed) */
#define PB_ADD(i) do { if (g_dprof > 0) { LONG64 _t = tk(); g_dpp[i] += _t - pb0; pb0 = _t; } } while (0)
static LONG64 g_dprof_set0, g_dprof_push, g_dprof_nb0[4], g_dprof_smp, g_dprof_smp_hit, g_dprof_bx_cand, g_dprof_bx_scans, g_dprof_bx_skips;
#define DPP_BEG() do { if (g_dprof > 0) g_dpp_t0 = tk(); } while (0)
#define DPP_ADD(i) do { if (g_dprof > 0) { LONG64 _t = tk(); g_dpp[i] += _t - g_dpp_t0; g_dpp_t0 = _t; } } while (0)
/* Kept across batches, as OpenGL's arena_put keeps them: a range stays in the ring, until it wraps, while write watch says no
 * page of it was written since it was copied (the scan at each submission stamps what the game wrote, nvn_front_ww_note what
 * this thread wrote). Without it every batch copied every range: ~20 MB a frame on the 70-Mii title. Memory that is not
 * write-watched (Linux before 6.7, Android) is copied once per batch, as before. SSBU_VK_RINGKEEP=0 (2: in-run A/B, off in
 * the odd 300-frame windows): per batch only. */
uint64_t nvn_front_range_keep(uint64_t addr, uint64_t size);
int nvn_front_range_kept_le(uint64_t addr, uint64_t size, uint64_t limit);   /* 1: trusted and newest <= limit, 2: trusted, newer, 0: not kept */
static int wwle_on(void) {   /* SSBU_VK_WWLE (default on, =0: ask the exact stamp, =2: in-run A/B): the bounded stamp validation in nvn_gl.c */
    static int mode = -1;
    if (mode < 0) { const char *e = getenv("SSBU_VK_WWLE"); mode = e ? atoi(e) : 1; }
    return mode == 1 || (mode == 2 && !((nvn_front_frame_next() / 300) & 1));
}
/* SSBU_VK_RINGOFF: 1 on (default), 0 off, 2 in-run A/B (off in the odd 300-frame windows), 3 (=check) on
 * with self-check. The check mode is the mkw-recomp practice: keep the fast path, recompute the answer
 * from the table it bypasses, and fail loudly on divergence. It changes no default behavior. */
static int ringoff_mode(void) {
    static int mode = -1;
    if (mode < 0) { const char *e = getenv("SSBU_VK_RINGOFF"); mode = e && !strcmp(e, "check") ? 3 : e ? atoi(e) : 1; }
    return mode;
}
static int ringoff_on(void) { int m = ringoff_mode(); return m == 1 || m == 3 || (m == 2 && !((nvn_front_frame_next() / 300) & 1)); }
static int ringoff_check(void) { return ringoff_mode() == 3; }
static uint32_t g_rslot[8192];   /* hash -> slot in R.acache (SSBU_VK_RINGOFF) */
#define RSLOT_NONE 0xFFFFFFFFu
static int g_rslot_init = 0;
static void ringoff_slot_init(void) { if (!g_rslot_init) { for (int i = 0; i < 8192; i++) g_rslot[i] = RSLOT_NONE; g_rslot_init = 1; } }
static unsigned ring_hash(uint64_t addr, uint64_t size) { return (unsigned)(((addr >> 4) ^ (size * 0x9E3779B1u)) * 2654435761u) >> 19; }
/* Read-only check of the promise a fast offset makes: a current-generation acache entry for this range
 * exists in the hash's probe chain and still holds that offset. */
static unsigned ring_probe(uint64_t addr, uint64_t size, uint64_t *off) {
    const unsigned h = ring_hash(addr, size);
    for (int probe = 0; probe < 8; probe++) {
        unsigned i = (h + (unsigned)probe) & 8191;
        if (R.acache[i].addr == addr && R.acache[i].size == size && R.acache[i].gen == R.gen && R.acache[i].wraps == R.ring_wraps) { *off = R.acache[i].off; return i; }
    }
    *off = ~0ull; return 8192;
}
static LONG64 g_ringoff_checked, g_cbnegring_checked;
static void ringoff_check_hit(uint64_t addr, uint64_t size, uint32_t slot, uint64_t off, const char *where) {
    if (!ringoff_check()) return;
    g_ringoff_checked++;
    uint64_t expected = ~0ull;
    unsigned found = ring_probe(addr, size, &expected);
    if (found == 8192 || expected != off || slot >= 8192 || R.acache[slot].addr != addr || R.acache[slot].size != size ||
        R.acache[slot].off != off || R.acache[slot].gen != R.gen || R.acache[slot].wraps != R.ring_wraps)
        vkd_fail("SSBU_VK_RINGOFF=check: %s at frame %lld range %llx+%llu returned slot %u offset %llx; the probe finds slot %u offset %llx\n",
                 where, (long long)nvn_front_frame_next(), (unsigned long long)addr, (unsigned long long)size, slot,
                 (unsigned long long)off, found, (unsigned long long)expected);
}
/* SSBU_VK_CBNEGRING=check verifies the bytes, not just the version words: the cached offset must still hold what
 * ring_put would copy for this range. An acache entry can be evicted while its ring bytes remain valid until the wrap,
 * so a table lookup is not the right oracle here. The snapshot choice is the same one ring_put makes. */
static int cbnegring_check(void);
const uint8_t *nvn_front_snap_copy(uint64_t addr, uint64_t size);
static void cbnegring_check_hit(uint64_t addr, uint64_t size, uint64_t off) {
    if (!cbnegring_check()) return;
    g_cbnegring_checked++;
    if (off > R.ring_size || size > R.ring_size - off || off + size > R.ring_pos)
        vkd_fail("SSBU_VK_CBNEGRING=check: frame %lld range %llx+%llu cached offset %llx is outside the live ring (size %llx, position %llx)\n",
                 (long long)nvn_front_frame_next(), (unsigned long long)addr, (unsigned long long)size,
                 (unsigned long long)off, (unsigned long long)R.ring_size, (unsigned long long)R.ring_pos);
    const uint8_t *src = nvn_front_snap_copy(addr, size);
    if (!src) src = (const uint8_t *)P(addr);
    if (size && src && memcmp((const uint8_t *)R.ring_mem.map + off, src, (size_t)size))
        vkd_fail("SSBU_VK_CBNEGRING=check: frame %lld range %llx+%llu cached offset %llx holds different bytes from the source ring_put would copy\n",
                 (long long)nvn_front_frame_next(), (unsigned long long)addr, (unsigned long long)size, (unsigned long long)off);
}
uint64_t nvn_front_ww_stamp(void);
void nvn_front_ww_note(uint64_t addr, uint64_t size);
static uint32_t g_ring_kgen;                       /* raised when this thread wrote guest memory somewhere it cannot name */
static LONG64 g_dprof_kept;
/* (A per-range snap+keep cache was tried here 2026-12-14: validation — the range's chunk stamp plus our own
 * writes overlapping it — cost about half a query and only ~35% of queries repeated, so look-ups did not move
 * (0.60-0.77 us/draw with it, 0.63-0.76 without). The fused ww_chunk_mark_trusted probe in nvn_gl.c stays.) */
static LONG64 g_rp_total;   /* DRAWPROF: ring_put whole (probe + look-ups + copies) */
/* last-N repeat of a (addr,size)->off (SSBU_VK_RPLAST, default on, =0 rollback): consecutive
 * lookups of the same few ranges skip the hash+probe (10 lookups/draw, ~8 of them repeats).
 * Validation mirrors the arlast fast path: the slot must still hold the same addr/size/off
 * with the current gen and wrap count. */
static uint64_t g_rp_last_addr[8], g_rp_last_size[8], g_rp_last_off[8];
static uint32_t g_rp_last_slot[8];
static int g_rp_last_n;
static int rp_last_on(void) { static int on = -1; if (on < 0) { const char *e = getenv("SSBU_VK_RPLAST"); on = e ? atoi(e) != 0 : 1; } return on; }
static void rp_last_add(uint64_t addr, uint64_t size, uint64_t off, uint32_t slot) {
    if (!rp_last_on()) return;
    int i = g_rp_last_n++ & 7;
    g_rp_last_addr[i] = addr; g_rp_last_size[i] = size; g_rp_last_off[i] = off; g_rp_last_slot[i] = slot;
}
static int rp_last_lookup(uint64_t addr, uint64_t size, uint64_t *off) {
    int lim = g_rp_last_n < 8 ? g_rp_last_n : 8;   /* a ring of 8: only the last 8 entries are live */
    for (int i = 0; i < lim; i++) if (g_rp_last_addr[i] == addr && g_rp_last_size[i] == size) {
        uint32_t slot = g_rp_last_slot[i];
        if (slot < 8192 && R.acache[slot].addr == addr && R.acache[slot].size == size &&
            R.acache[slot].off == g_rp_last_off[i] && R.acache[slot].gen == R.gen && R.acache[slot].wraps == R.ring_wraps) {
            *off = g_rp_last_off[i];
            return 1;
        }
        return 0;
    }
    return 0;
}
static uint64_t ring_put(uint64_t addr, uint64_t size) {
    LONG64 rp0 = g_dprof > 0 ? tk() : 0;
    static int mode = -1;
    if (mode < 0) mode = getenv("SSBU_VK_RINGKEEP") ? atoi(getenv("SSBU_VK_RINGKEEP")) : 1;
    if (g_dprof > 0) g_dprof_puts++;
    /* Same result as the table's current-generation hit, when its exact slot still
     * holds the entry. The slot check preserves collision-eviction behavior; the
     * generation and wrap checks keep this shortcut inside the ring's lifetime. */
    if (R.arlast.valid && R.arlast.probe >= 2 && R.arlast.addr == addr && R.arlast.size == size && R.arlast.gen == R.gen && R.arlast.wraps == R.ring_wraps &&
        R.arlast.slot < 8192 && R.acache[R.arlast.slot].addr == addr && R.acache[R.arlast.slot].size == size &&
        R.acache[R.arlast.slot].off == R.arlast.off && R.acache[R.arlast.slot].gen == R.gen && R.acache[R.arlast.slot].wraps == R.ring_wraps) {
        if (g_dprof > 0) { g_dprof_hits++; g_dprof_fast++; g_rp_total += tk() - rp0; }
        return R.arlast.off;
    }
    {   uint64_t loff; if (rp_last_on() && rp_last_lookup(addr, size, &loff)) return loff; }
    const unsigned h = (unsigned)(((addr >> 4) ^ (size * 0x9E3779B1u)) * 2654435761u) >> 19;
    if (ringoff_on()) {
        ringoff_slot_init();
        uint32_t slot = g_rslot[h];
        if (slot != RSLOT_NONE) {
            if (R.acache[slot].addr == addr && R.acache[slot].size == size && R.acache[slot].gen == R.gen && R.acache[slot].wraps == R.ring_wraps) {
                const uint64_t off = R.acache[slot].off;
                ringoff_check_hit(addr, size, slot, off, "ring_put g_rslot");
                if (g_dprof > 0) { g_dprof_hits++; g_dprof_fast++; g_rp_total += tk() - rp0; }
                return off;
            }
        }
    }
    unsigned pick = 8192, found = 8192;
    for (int probe = 0; probe < 8; probe++) {
        const unsigned i = (h + (unsigned)probe) & 8191;
        if (R.acache[i].addr == addr && R.acache[i].size == size) {
            if (R.acache[i].gen == R.gen) {
                R.arlast.addr = addr; R.arlast.size = size; R.arlast.off = R.acache[i].off;
                R.arlast.gen = R.gen; R.arlast.wraps = R.ring_wraps; R.arlast.slot = i; R.arlast.probe = (uint8_t)probe; R.arlast.valid = 1;
                rp_last_add(addr, size, R.acache[i].off, i);
                g_rslot[h] = i;   /* SSBU_VK_RINGOFF: remember the slot for later lookups of this range */
                if (g_dprof > 0) { g_dprof_hits++; g_rp_total += tk() - rp0; }
                return R.acache[i].off;
            }
            found = i;
            break;
        }
        if (pick == 8192 && R.acache[i].gen != R.gen && (!R.acache[i].stamp || R.acache[i].wraps != R.ring_wraps || R.acache[i].kgen != g_ring_kgen)) pick = i;
    }
    LONG64 t0 = g_dprof > 0 ? tk() : 0;
    const uint8_t *cp = nvn_front_snap_copy(addr, size);      /* the game rewrote it after the submission: what it held then */
    int keptst = 0;   /* SSBU_VK_WWLE: 1 = kept-trusted and not newer than the cached entry's stamp (reused below), 2 = trusted (the new entry takes the ww stamp), 0 = not kept */
    if (!cp && (mode == 1 || (mode == 2 && !((nvn_front_frame_next() / 300) & 1)))) {
        if (wwle_on() && found < 8192) keptst = nvn_front_range_kept_le(addr, size, R.acache[found].stamp);
        else { const uint64_t now = nvn_front_range_keep(addr, size); keptst = now ? 2 : 0; if (found < 8192 && now && R.acache[found].stamp && now <= R.acache[found].stamp) keptst = 1; }
    }
    LONG64 t1 = g_dprof > 0 ? tk() : 0;
    if (found < 8192 && keptst == 1 && R.acache[found].stamp && R.acache[found].wraps == R.ring_wraps && R.acache[found].kgen == g_ring_kgen) {
        R.acache[found].gen = R.gen;
        R.arlast.addr = addr; R.arlast.size = size; R.arlast.off = R.acache[found].off;
        R.arlast.gen = R.gen; R.arlast.wraps = R.ring_wraps; R.arlast.slot = found; R.arlast.probe = (uint8_t)((found - h) & 8191); R.arlast.valid = 1;
        rp_last_add(addr, size, R.acache[found].off, found);
        g_rslot[h] = found;
        if (g_dprof > 0) { g_dprof_kept++; g_dprof_snap += t1 - t0; g_rp_total += tk() - rp0; }
        return R.acache[found].off;
    }
    const unsigned to = found < 8192 ? found : pick < 8192 ? pick : h & 8191;
    const uint64_t stamp = keptst ? nvn_front_ww_stamp() : 0;      /* before it is read: a write after this gets a larger stamp */
    uint64_t off = ring_raw(cp ? cp : P(addr), size);
    if (g_dprof > 0) { g_dprof_snap += t1 - t0; g_dprof_copy += tk() - t1; g_dprof_bytes += (LONG64)size; }
    R.acache[to].addr = addr; R.acache[to].size = size; R.acache[to].off = off; R.acache[to].gen = R.gen;
    R.acache[to].stamp = stamp; R.acache[to].wraps = R.ring_wraps; R.acache[to].kgen = g_ring_kgen;
    R.arlast.addr = addr; R.arlast.size = size; R.arlast.off = off;
    R.arlast.gen = R.gen; R.arlast.wraps = R.ring_wraps; R.arlast.slot = to; R.arlast.probe = (uint8_t)((to - h) & 8191); R.arlast.valid = 1;
    rp_last_add(addr, size, off, to);
    g_rslot[h] = to;   /* SSBU_VK_RINGOFF: remember the slot for later lookups of this range */
    if (g_dprof > 0) g_rp_total += tk() - rp0;
    return off;
}

/* ---------------------------------------------------------------- formats */
static VkFormat comp_fmt(int comps, int i) {
    static const int b8[4] = {VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM, VK_FORMAT_R8G8B8_UNORM, VK_FORMAT_R8G8B8A8_UNORM}, b16[4] = {VK_FORMAT_R16_UNORM, VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16B16_UNORM, VK_FORMAT_R16G16B16A16_UNORM},
                     b32[4] = {VK_FORMAT_R32_UINT, VK_FORMAT_R32G32_UINT, VK_FORMAT_R32G32B32_UINT, VK_FORMAT_R32G32B32A32_UINT};
    static const struct { uint8_t w, o; } m[12] = {{8, 0}, {8, 1}, {8, 4}, {8, 5}, {16, 6}, {16, 0}, {16, 1}, {16, 4}, {16, 5}, {32, 2}, {32, 0}, {32, 1}};      /* offsets: UNORM 0 SNORM 1 USCALED 2 SSCALED 3 UINT 4 SINT 5 SFLOAT 6; 32-bit: UINT 0 SINT 1 SFLOAT 2 */
    return (VkFormat)((m[i].w == 8 ? b8 : m[i].w == 16 ? b16 : b32)[comps - 1] + m[i].o);
}
static int fmt_supported(VkFormat f, VkFlags need) { VkFormatProperties p; vkGetPhysicalDeviceFormatProperties(V.gpu, f, &p); return (p.optimalTilingFeatures & need) == need; }
static int acd_on(void) {   /* ASTC blocks decoded on the GPU (decode 3, astc_decode_vk.comp) instead of in software (decode 1): SSBU_VK_GPU_ASTC=0 = software */
    static int on = -1;
    if (on < 0) { const char *e = getenv("SSBU_VK_GPU_ASTC"); on = !(e && !atoi(e)); printf("nvn_vk: ASTC textures decoded %s (SSBU_VK_GPU_ASTC=0: the software decoder)\n", on ? "on the GPU (astc_decode_vk.comp)" : "in software"); }
    return on;
}
/* NVN texture format -> Vulkan. *expand = 1 + component kind when a 3-component format is stored with 4; *decode = 1 when the texels are decoded to RGBA8 on the CPU,
 * 2 when BC blocks are decoded to RGBA8 on the GPU (g_no_bc), 3 when ASTC blocks are (acd_flush, below). */
static VkFormat tex_vkfmt(int nf, int *expand, int *decode) {
    static int d24 = -1, d24s8;
    static uint8_t astc_ok[28];                    /* per ASTC format (14 block sizes x UNORM/SRGB): the feature flag alone was trusted (issue #77) */
    if (d24 < 0) { d24 = fmt_supported(VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT); d24s8 = fmt_supported(VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT);
        {   /* Issue #77: on Intel, ASTC feature flags are set but whole textures decode to flat/wrong texels (magenta/
             * green/blue bands over the island, black silhouettes on a UHD 620) - a properties probe cannot see
             * that, only a content probe could. Until one exists, Intel decodes ASTC like the no-ASTC path below
             * (GPU decode by default, SSBU_VK_GPU_ASTC=0 software); SSBU_VK_NO_ASTC=0 opts back into native sampling,
             * =1 forces the decode on any GPU. */
            const char *na = getenv("SSBU_VK_NO_ASTC");
            int no_astc = na && na[0] ? atoi(na) != 0 : V.props.vendorID == 0x8086;
            if (D.f2.features.textureCompressionASTC_LDR != 0 && !no_astc) {
                int bad = 0;
                for (int i = 0; i < 28; i++) { astc_ok[i] = (uint8_t)fmt_supported((VkFormat)(VK_FORMAT_ASTC_4x4_UNORM_BLOCK + i), VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT); if (!astc_ok[i]) bad++; }
                printf("nvn_vk: ASTC formats: %d of 28 not usable as sampled images here (those decode to RGBA8 instead)\n", bad);
            } else if (D.f2.features.textureCompressionASTC_LDR != 0 && V.props.vendorID == 0x8086 && !(na && na[0]))
                printf("nvn_vk: Intel GPU: ASTC textures decode to RGBA8 instead of being sampled natively (issue #77; SSBU_VK_NO_ASTC=0: native ASTC)\n");
        }
        if (getenv("SSBU_VK_TEST") && (atoi(getenv("SSBU_VK_TEST")) & 8)) { d24 = d24s8 = 0; printf("nvn_vk: TEST (SSBU_VK_TEST bit 8): 24-bit depth formats not used: D32_SFLOAT / D32_SFLOAT_S8 as on a GPU without them\n"); } }      /* session 14: the missing stage pieces on NVIDIA only */
    *expand = 0; *decode = 0;
    if ((nf >= 0x01 && nf <= 0x30) || (nf >= 0x6D && nf <= 0x78)) {
        int comps = nf >= 0x6D ? 4 : (nf - 1) / 12 + 1, i = nf >= 0x6D ? nf - 0x6D : (nf - 1) % 12;
        if (comps == 3) { *expand = 1 + i; comps = 4; }
        return comp_fmt(comps, i);
    }
    if (nf >= 0x79 && nf <= 0x94) {
        int ai = 2 * ((nf - 0x79) % 14) + (nf >= 0x87);
        if (astc_ok[ai]) return (VkFormat)(VK_FORMAT_ASTC_4x4_UNORM_BLOCK + ai);
        *decode = acd_on() ? 3 : 1;
        return nf >= 0x87 ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    }
    if (g_no_bc && nf >= 0x41 && nf <= 0x50) {    /* BC6H (0x4F, 0x50; not in the game) on the CPU */
        *decode = nf >= 0x4F ? 1 : 2;
        return nf == 0x4A || nf == 0x4C ? VK_FORMAT_R8G8B8A8_SNORM : (nf >= 0x45 && nf <= 0x48) || nf == 0x4E ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    }
    switch (nf) {
    case 0x31: return VK_FORMAT_S8_UINT; case 0x32: return VK_FORMAT_D16_UNORM; case 0x33: return d24 ? VK_FORMAT_X8_D24_UNORM_PACK32 : VK_FORMAT_D32_SFLOAT; case 0x34: return VK_FORMAT_D32_SFLOAT;
    case 0x35: return d24s8 ? VK_FORMAT_D24_UNORM_S8_UINT : VK_FORMAT_D32_SFLOAT_S8_UINT; case 0x36: return VK_FORMAT_D32_SFLOAT_S8_UINT;
    case 0x37: case 0x38: return VK_FORMAT_R8G8B8A8_SRGB; case 0x39: return VK_FORMAT_R4G4B4A4_UNORM_PACK16; case 0x3A: case 0x3B: return VK_FORMAT_R5G5B5A1_UNORM_PACK16;
    case 0x3C: return VK_FORMAT_R5G6B5_UNORM_PACK16; case 0x3D: return VK_FORMAT_A2B10G10R10_UNORM_PACK32; case 0x3E: return VK_FORMAT_A2B10G10R10_UINT_PACK32;
    case 0x3F: return VK_FORMAT_B10G11R11_UFLOAT_PACK32; case 0x40: return VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;
    case 0x41: return VK_FORMAT_BC1_RGB_UNORM_BLOCK; case 0x42: return VK_FORMAT_BC1_RGBA_UNORM_BLOCK; case 0x43: return VK_FORMAT_BC2_UNORM_BLOCK; case 0x44: return VK_FORMAT_BC3_UNORM_BLOCK;
    case 0x45: return VK_FORMAT_BC1_RGB_SRGB_BLOCK; case 0x46: return VK_FORMAT_BC1_RGBA_SRGB_BLOCK; case 0x47: return VK_FORMAT_BC2_SRGB_BLOCK; case 0x48: return VK_FORMAT_BC3_SRGB_BLOCK;
    case 0x49: return VK_FORMAT_BC4_UNORM_BLOCK; case 0x4A: return VK_FORMAT_BC4_SNORM_BLOCK; case 0x4B: return VK_FORMAT_BC5_UNORM_BLOCK; case 0x4C: return VK_FORMAT_BC5_SNORM_BLOCK;
    case 0x4D: return VK_FORMAT_BC7_UNORM_BLOCK; case 0x4E: return VK_FORMAT_BC7_SRGB_BLOCK; case 0x4F: return VK_FORMAT_BC6H_SFLOAT_BLOCK; case 0x50: return VK_FORMAT_BC6H_UFLOAT_BLOCK;
    case 0x95: return VK_FORMAT_B5G6R5_UNORM_PACK16; case 0x99: case 0x9A: return VK_FORMAT_B8G8R8A8_UNORM; case 0x9B: case 0x9C: return VK_FORMAT_B8G8R8A8_SRGB;
    }
    return VK_FORMAT_UNDEFINED;
}
static VkFlags fmt_aspect(VkFormat f) {
    switch (f) {
    case VK_FORMAT_D16_UNORM: case VK_FORMAT_X8_D24_UNORM_PACK32: case VK_FORMAT_D32_SFLOAT: return VK_IMAGE_ASPECT_DEPTH_BIT;
    case VK_FORMAT_S8_UINT: return VK_IMAGE_ASPECT_STENCIL_BIT;
    case VK_FORMAT_D24_UNORM_S8_UINT: case VK_FORMAT_D32_SFLOAT_S8_UINT: return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    default: return VK_IMAGE_ASPECT_COLOR_BIT;
    }
}
/* 2026-10-20 (render bugs V): NVN vertex format 0x69 (A2B10G10R10 SNORM: the stages' normals / tangents) on a GPU without it as
 * a vertex format, or on AMD (signed 2_10_10_10 fetches: alpha read as unsigned on older AMD hardware / drivers, broken
 * fetches in some Windows drivers; a suspect, NOT confirmed, of the player report of 2026-10-20: a stage drawn wrong on an
 * AMD GPU while the fighters were right): the attribute is fetched as R32_UINT and the vertex code decodes it
 * (mx_translate: bit 16 + n of the stage key's int_attrs). SSBU_VK_TEST bit 512 (test only): the same on any GPU. */
static int vfmt_snorm_emu(void) {
    static int on = -1;
    if (on < 0) {
        VkFormatProperties fp; memset(&fp, 0, sizeof fp);
        vkGetPhysicalDeviceFormatProperties(V.gpu, VK_FORMAT_A2B10G10R10_SNORM_PACK32, &fp);
        int test = getenv("SSBU_VK_TEST") && (atoi(getenv("SSBU_VK_TEST")) & 512);
        on = test || !(fp.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) || V.props.vendorID == 0x1002;      /* AMD: 2_10_10_10 signed fetches have a history of driver faults (alpha read unsigned, broken fetches): decoded by us there */
        printf("nvn_vk: vertex format A2B10G10R10_SNORM (NVN 0x69): %s%s\n", (fp.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) ? "a vertex format on this GPU" : "NOT a vertex format on this GPU",
               on ? (V.props.vendorID == 0x1002 ? ": AMD: fetched as R32_UINT and decoded by the vertex code" : ": fetched as R32_UINT and decoded by the vertex code") : "");
    }
    return on;
}
static VkFormat vertex_vkfmt(int nf) {
    if (nf == 0x69 && vfmt_snorm_emu()) return VK_FORMAT_R32_UINT;
    if ((nf >= 0x01 && nf <= 0x30) || (nf >= 0x6D && nf <= 0x78)) return comp_fmt(nf >= 0x6D ? 4 : (nf - 1) / 12 + 1, nf >= 0x6D ? nf - 0x6D : (nf - 1) % 12);
    if (nf >= 0x51 && nf <= 0x68) {
        int comps = (nf - 0x51) / 6 + 1, t = (nf - 0x51) % 6;
        if (t >= 4) return VK_FORMAT_UNDEFINED;                       /* 32-bit scaled: Vulkan has none */
        return (VkFormat)(comp_fmt(comps, t < 2 ? 0 : 5) + 2 + (t & 1));
    }
    switch (nf) {
    case 0x3D: return VK_FORMAT_A2B10G10R10_UNORM_PACK32; case 0x3E: return VK_FORMAT_A2B10G10R10_UINT_PACK32; case 0x69: return VK_FORMAT_A2B10G10R10_SNORM_PACK32;
    case 0x6A: return VK_FORMAT_A2B10G10R10_SINT_PACK32; case 0x6B: return VK_FORMAT_A2B10G10R10_USCALED_PACK32; case 0x6C: return VK_FORMAT_A2B10G10R10_SSCALED_PACK32;
    }
    return VK_FORMAT_UNDEFINED;
}

/* ---------------------------------------------------------------- images */
typedef struct VView { EView e; int vtype, attach; VkImageView view; uint64_t id; struct VView *next; } VView;
static uint64_t g_view_id;
struct VTex {
    uint32_t magic; Tex *t; VkImage img; VMem mem; VkFormat fmt; VkImageLayout layout; VkFlags aspect;
    int w, h, d, levels, layers, samples, expand, decode, is3d, feedback, bpb, bw, bh;
    int rs; float sx, sy;                          /* track O: rs = 1 when the image is scaled from the game's texture, smaller or larger (w, h are the image's; sx, sy = image / game; PR #8) */
    VView *views; VTex *next, *prev;
    VTex *shadow; int shadow_ok;                   /* 2026-10-21 (AMD render bugs): a copy of this depth target for the shaders that sample it while it is bound (depth_copy_on) */
    VkBuffer bk; VMem bk_mem; uint32_t bk_ok;      /* decode 2 (no BC textures on the GPU): the blocks the GPU wrote into layer 0's levels (bit = level), for copy-backs (bk_level) */
    uint32_t ci_type, ci_usage, ci_flags; int nfmt; /* what it was made with (the image pool, vpool_take) */
};
/* ---- Track O: internal resolution scale (graphics.ini resolution_scale; SSBU_VK_SCALE wins; plan\phases\O1_options.md, session 7).
 * A texture of the screen class (2D, one layer, attachable, the game's size exactly 1920x1080 >> k, k = 0..6) gets an image
 * of round(size * scale); everything the game says in ITS pixels about such an image is converted where it is used:
 * viewport, scissor, clear rectangles, copy / blit / resolve / downsample regions, uploads and read-backs (through a
 * temporary image of the game's size), the crop of the present. The size table of the shaders (c2) and the regions the game
 * reads keep the game's sizes. Fragment stages are translated with MxIn.screen_scale (another hash: ssrc_hb). At 1.0 none
 * of this runs: every branch is behind RS_ON or VTex.rs / R.pass_rs, which are then 0. */
static float g_rs = -1.0f;
static LONG64 g_rs_images, g_rs_stages, g_rs_fcs, g_rs_tf, g_rs_up, g_rs_down, g_rs_blits;
static LONG64 g_rs_bytes;                          /* PR #8 review: device memory taken by the scaled images made (reported at exit: what a scale above 1.0 costs) */
#define RS_MAX 2.0f                                /* PR #8 (stephenjayakar): the upper limit of resolution_scale / SSBU_VK_SCALE (was 1.0; the PR's 4.0 capped at 2.0) */
static float rs_scale(void) {
    if (g_rs < 0) {
        const char *e = getenv("SSBU_VK_SCALE");
        float v = e && atof(e) > 0 ? (float)atof(e) : gfx_options()->scale;
        if (v < 0.25f) v = 0.25f;
        /* PR #8 (stephenjayakar): above 1.0 = supersampling (the present reduces the picture in 2:1 steps, rs_reduce). The PR
         * allowed up to 4.0; capped at 2.0 here (review 2026-10-16): 2.0 is the 4K case that was measured, the screen-class
         * targets' memory grows with the square of the scale and a failed vkAllocateMemory is fatal (vmem_alloc -> vkd_fail) */
        if (v > RS_MAX) v = RS_MAX;
        g_rs = v;
    }
    return g_rs;
}
#define RS_ON (rs_scale() != 1.0f)
/* Widescreen (graphics.ini widescreen = auto, nvn_gl.c wide_k, tomo.c's camera hooks): a screen-class target is made
 * wide_k times wider (sx carries it, sy does not: the per-axis plumbing of track O does the rest), the game's cameras
 * already project the wider view, and only the 2D vertex squeeze (mx_translate.c, mx_wide push member) and the
 * per-axis mx_fcs remain here. wide_on() is a cached float compare, like RS_ON. */
float nvn_wide_k(void);                        /* nvn_gl.c */
int nvn_wide_camera_on(void);                  /* nvn_gl.c: tomo.c's camera hooks installed */
static float vk_wide_k(void) { return nvn_wide_k(); }
static int wide_on(void) { return vk_wide_k() != 1.0f; }
#define RSX_ON (RS_ON || wide_on())            /* a screen-class image is made at another size (scale and/or width) */
static int rs_screen_class(int w, int h) { for (int k = 0; k < 7; k++) if (w == 1920 >> k && h == 1080 >> k) return 1; return 0; }
/* A coordinate of the game's grid on a scaled image (nearest image texel edge, inside 0..max). */
static int rs_edge(int v, float s, int max) { int r = (int)floorf((float)v * s + 0.5f); return r < 0 ? 0 : r > max ? max : r; }
/* Session 9: the textures of the game's window (nvn_gl.c win_initialize keeps the list; also noted here at every present).
 * SSBU_VK_UI_NATIVE=1 (resolution scale, experiment): a window texture is NOT scaled, so what the game draws straight into it
 * (its last full-screen pass and the 2D interface after it) is drawn at the game's 1920x1080. */
int nvn_front_tex_is_window(const Tex *t);
static Tex *g_wintex[8];
static LONG64 g_rs_mixed;
static int wintex_is(const Tex *t) { if (nvn_front_tex_is_window(t)) return 1; for (int i = 0; i < 8; i++) if (g_wintex[i] == t) return 1; return 0; }
static void wintex_note(Tex *t) { if (!t || wintex_is(t)) return; for (int i = 0; i < 8; i++) if (!g_wintex[i]) { g_wintex[i] = t; return; } }
static int rs_ui_native(void) { static int on = -1; if (on < 0) on = getenv("SSBU_VK_UI_NATIVE") && atoi(getenv("SSBU_VK_UI_NATIVE")); return on; }
static VTex *g_vtex_all;
static struct { VTex *vt; uint64_t serial; } *g_garbage;
static int g_ngarbage, g_garbage_cap;
static VkFlags layout_access(VkImageLayout l) {
    switch (l) {
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL: return VK_ACCESS_TRANSFER_WRITE_BIT; case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL: return VK_ACCESS_TRANSFER_READ_BIT;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL: return VK_ACCESS_SHADER_READ_BIT; case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL: return VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL: return VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    case VK_IMAGE_LAYOUT_GENERAL: return VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    default: return 0;
    }
}
/* The stages a layout is used in: a layout change waits only for those uses before it and holds only those after it
 * (ALL_COMMANDS both ways drained the GPU at each of the island's ~60 target switches a frame, 2026-11-03).
 * SSBU_VK_BARRIER_ALL=1 (test): ALL_COMMANDS both ways as before. */
static VkPipelineStageFlags layout_stages(VkImageLayout l, int src) {
    switch (l) {
    case VK_IMAGE_LAYOUT_UNDEFINED: return src ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL: case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL: return VK_PIPELINE_STAGE_TRANSFER_BIT;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL: return VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL: return VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL: return VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    default: return VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;      /* GENERAL: any use */
    }
}
static void image_barrier(VkImage img, VkFlags aspect, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    DBG_ASSERT(!R.in_pass, "debug: an image layout change inside a render pass");
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = img;
    b.subresourceRange.aspectMask = aspect; b.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS; b.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
    b.srcAccessMask = layout_access(from); b.dstAccessMask = layout_access(to); b.oldLayout = from; b.newLayout = to;
    CKPT_OP("layout change (image, from, to)", img, from, to, aspect);
    static int all = -1;
    if (all < 0) all = getenv("SSBU_VK_BARRIER_ALL") ? atoi(getenv("SSBU_VK_BARRIER_ALL")) : 0;      /* 2: in-run A/B, the old way in every other 300 frames (odd windows) */
    int use_all = all == 1 || (all == 2 && (nvn_front_frame_next() / 300) % 2);
    vkCmdPipelineBarrier(R.cmd, use_all ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : layout_stages(from, 1), use_all ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : layout_stages(to, 0), 0, 0, NULL, 0, NULL, 1, &b);
}
static void vt_layout(VTex *vt, VkImageLayout to) {
    if (vt->layout == to) return;
    pass_end();
    cmd_begin();
    image_barrier(vt->img, vt->aspect, vt->layout, to);
    vt->layout = to;
}
/* An image about to be written again in the layout its last writes left it in (a target of consecutive passes, a target that is
 * also sampled, copies inside one image). vt_layout does nothing there, and two passes have no order of their own: the new one
 * could load, blend with or sample texels the old one was still writing. The soft contact shadows beside buildings came and
 * went for single frames (2027-01-02). SSBU_VK_TARGETSYNC=0: as before (A/B). */
static LONG64 g_target_syncs;
static void vt_layout_rw(VTex *vt, VkImageLayout to) {
    static int mode = -1;                          /* 2: in-run A/B, off in the odd 300-frame windows */
    if (mode < 0) { const char *e = getenv("SSBU_VK_TARGETSYNC"); mode = e ? atoi(e) : 1; }
    if (vt->layout != to || !mode || (mode == 2 && ((nvn_front_frame_next() / 300) & 1))) { vt_layout(vt, to); return; }
    pass_end();
    cmd_begin();
    /* only what touches a target: its writes, the shaders sampling it, copies. Not ALL_COMMANDS, which a GENERAL layout gets
     * in image_barrier: that drained the GPU at each of the ~100 passes a frame whose target is also sampled. */
    const int colour = vt->aspect == VK_IMAGE_ASPECT_COLOR_BIT, general = to == VK_IMAGE_LAYOUT_GENERAL;
    const VkFlags wr = colour ? VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT : VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, rd = colour ? VK_ACCESS_COLOR_ATTACHMENT_READ_BIT : VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    const VkPipelineStageFlags st = (colour ? VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT) |
                                    (general ? VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT : 0);
    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED; b.image = vt->img;
    b.subresourceRange.aspectMask = vt->aspect; b.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS; b.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
    b.srcAccessMask = wr | (general ? VK_ACCESS_TRANSFER_WRITE_BIT : 0);
    b.dstAccessMask = wr | rd | (general ? VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT : 0);
    b.oldLayout = b.newLayout = to;
    CKPT_OP("target written again (image, layout)", vt->img, to, vt->aspect, 0);
    vkCmdPipelineBarrier(R.cmd, st, st, 0, 0, NULL, 0, NULL, 1, &b);
    g_target_syncs++;
}
static LONG64 g_depth_copies;                         /* depth_shadow: copies made */
static void vt_check(VTex *vt) { if (vt->magic != 0x56544558) vkd_fail("an image is used after it was destroyed (texture record %p)", (void *)vt); }
static void vt_destroy(VTex *vt) {
    if (vt->shadow) {
        VTex *sh = vt->shadow;
        for (VView *v = sh->views, *n; v; v = n) { n = v->next; vkDestroyImageView(V.device, v->view, NULL); free(v); }
        vkDestroyImage(V.device, sh->img, NULL); vmem_free(sh->mem); free(sh); vt->shadow = NULL; R.images_live--;
    }
    for (VView *v = vt->views, *n; v; v = n) { n = v->next; vkDestroyImageView(V.device, v->view, NULL); free(v); }
    vkDestroyImage(V.device, vt->img, NULL);
    vmem_free(vt->mem);
    if (vt->bk) { vkDestroyBuffer(V.device, vt->bk, NULL); vmem_free(vt->bk_mem); }
    if (vt->prev) vt->prev->next = vt->next; else g_vtex_all = vt->next;
    if (vt->next) vt->next->prev = vt->prev;
    vt->magic = 0xDEADDEAD; R.images_live--;
    free(vt);
}
static void garbage_collect(void) {
    int n = 0;
    LONG64 t0 = g_ngarbage ? tk() : 0;
    for (int i = 0; i < g_ngarbage; i++) if (g_garbage[i].serial <= R.done) vt_destroy(g_garbage[i].vt); else g_garbage[n++] = g_garbage[i];
    if (t0 && g_ngarbage - n >= 50) {              /* session 8: what destroying many images at once costs (the end of a screen) */
        LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
        double ms = (double)(tk() - t0) * 1000.0 / (double)fq.QuadPart;
        static int nl;
        if (ms > 10.0 && nl++ < 40) printf("nvn_vk_tex: frame %lld: %d images destroyed in %.1f ms\n", (long long)nvn_front_frame_next(), g_ngarbage - n, ms);
    }
    g_ngarbage = n;
}
static void alias_handoff_vk(Tex *t);
static void rt_note_cpu_read_vk(Tex *t, int level);
Tex *g_probe_tex[64]; int g_probe_n;                 /* TEST (SSBU_VK_UILOG): colour targets of the logged frame, read back at its present */
static size_t read_region(Tex *t, const View *vp, const int *r, void *out, int64_t row_stride, int64_t image_stride);
static void probe_pass(void) {                       /* TEST (SSBU_VK_UILOG): after each pass of the logged frame, the centre texels of its colour target 0 */
    static int uil = -2, busy, np;
    if (uil == -2) uil = getenv("SSBU_VK_UILOG") ? atoi(getenv("SSBU_VK_UILOG")) : -1;
    if (uil <= 0 || g_battle_frames != uil || busy) return;
    Tex *pt = R.ncol ? R.col[0].tex : NULL;
    VTex *pv = pt && !pt->dead ? pt->vk : NULL;
    if (!pv || pv->decode || pv->expand || pv->samples > 1 || pv->bpb > 8 || pt->b.width < 3 || pt->b.height < 3) { printf("nvn_vk_pp: pass %d: (not read)\n", np++); return; }
    busy = 1;
    uint8_t px[256];
    int bpb = pv->bpb, rr[6] = {pt->b.width / 2 - 1, pt->b.height / 2 - 1, 0, 3, 3, 1};
    memset(px, 0xee, sizeof px);
    read_region(pt, NULL, rr, px, 0, 0);
    printf("nvn_vk_pp: pass %d: %dx%d format 0x%x target %d%s:", np++, pt->b.width, pt->b.height, pt->b.format, pt->b.target, wintex_is(pt) ? " WINDOW" : "");
    for (int q = 0; q < 9 * bpb && q < 36; q++) printf("%s%02x", q % bpb ? "" : " ", px[q]);
    printf("\n");
    cmd_begin();
    busy = 0;
}
/* The game makes its ~22 render targets anew every frame (a frame graph: new texture objects over the same memory, finalized
 * at the end of the frame; 2026-11-03: 28 images and 109 views made and destroyed per frame). A finalized render target's image
 * waits here for the next texture of its shape, with its views. Over the same memory it keeps its picture, as the console's
 * memory would; from other memory it is cleared as a new image is. In the queue's order the image's earlier uses come first, so
 * it need not wait for them. Unclaimed for two seconds it goes. SSBU_VK_IMGPOOL=0: off. */
#define VPOOL_MAX 128
static struct { VTex *vt; uint8_t *mem; long long frame; } g_vpool[VPOOL_MAX];
static int g_vpool_n;
static LONG64 g_vpool_same, g_vpool_other;
static void garbage_add(VTex *vt) {
    if (g_ngarbage == g_garbage_cap) { g_garbage_cap = g_garbage_cap ? g_garbage_cap * 2 : 256; g_garbage = realloc(g_garbage, sizeof *g_garbage * (size_t)g_garbage_cap); }
    g_garbage[g_ngarbage].vt = vt; g_garbage[g_ngarbage++].serial = R.serial + 1;       /* the command buffer being recorded may still name it */
}
static int bdlog_on(void) { static int on = -1; if (on < 0) { const char *e = getenv("SSBU_VK_BDLOG"); on = e ? atoi(e) : 0; } return on; }   /* TEST: who writes the 1920x1080 format-0x25 backdrop texture (the fountain-menu bug) */
static int bd_tex(const Tex *t) { return t && !t->dead && t->b.format == 0x25 && t->b.width == 1920 && t->b.height == 1080; }
static Tex *g_bd_fresh;              /* TEST: a bd texture just made with a fresh (non-pooled) image: its passes are the backdrop capture */
static LONG64 g_bd_fresh_frame;
static Tex *g_bd_dump;               /* dumped at the next present (flicker/bd_<frame>.bmp) */
static Tex *g_thumb_tex;             /* TEST: first 240x135 format-0x25 pass target after frame 2500 (the #5390 thumbnail writer): logged, then dumped */
static int g_flk_log;                /* (declared here: the F12 draw log below; the bd trigger at pass_begin turns it on) */
static int vpool_put(VTex *vt, Tex *t) {
    static int on = -1;
    if (on < 0) on = getenv("SSBU_VK_IMGPOOL") ? atoi(getenv("SSBU_VK_IMGPOOL")) : 1;      /* 2: in-run A/B, off in the odd 300-frame windows */
    if (!on || (on == 2 && (nvn_front_frame_next() / 300) & 1) || !t->rt_tick || !vt->ci_usage || vt->decode || vt->expand || g_vpool_n == VPOOL_MAX) return 0;
    g_vpool[g_vpool_n].vt = vt; g_vpool[g_vpool_n].mem = t->mem; g_vpool[g_vpool_n++].frame = nvn_front_frame_next();
    return 1;
}
static VTex *vpool_take(const VkImageCreateInfo *ci, const VTex *want, const Tex *t, int *same) {
    int at = -1;
    for (int i = g_vpool_n - 1; i >= 0; i--) {
        const VTex *o = g_vpool[i].vt;
        if (o->fmt != want->fmt || o->nfmt != want->nfmt || o->w != want->w || o->h != want->h || o->d != want->d || o->levels != want->levels || o->layers != want->layers || o->samples != want->samples ||
            o->is3d != want->is3d || o->rs != want->rs || o->ci_type != (uint32_t)ci->imageType || o->ci_usage != ci->usage || o->ci_flags != ci->flags) continue;
        if (g_vpool[i].mem == t->mem) { at = i; break; }
        if (at < 0) at = i;
    }
    if (at < 0) return NULL;
    VTex *o = g_vpool[at].vt;
    *same = g_vpool[at].mem == t->mem;
    if (*same) g_vpool_same++; else g_vpool_other++;
    g_vpool[at] = g_vpool[--g_vpool_n];
    return o;
}
static void vpool_age(void) {                         /* after a present */
    long long now = nvn_front_frame_next();
    for (int i = 0; i < g_vpool_n; ) {
        if (now - g_vpool[i].frame < 120) { i++; continue; }
        garbage_add(g_vpool[i].vt);
        g_vpool[i] = g_vpool[--g_vpool_n];
    }
}
static void vk_drop(int kind, void *host) {
    if (kind != K_TEX) return;
    Tex *t = host;
    VTex *vt = t->vk;
    if (!vt) return;
    if (t->rt_tick) alias_handoff_vk(t);
    if (bdlog_on() && bd_tex(t)) printf("bdlog: frame %lld drop mem %p guest %llx rt %lld at %lld gw %d\n", (long long)nvn_front_frame_next(), (void *)t->mem, (unsigned long long)t->guest, t->rt_tick, t->alias_tick, t->gpu_written);
    t->vk = NULL;
    for (int i = 0; i < 8; i++) if (R.col[i].tex == t) { pass_end(); R.col[i].tex = NULL; }
    if (R.depth.tex == t) { pass_end(); R.depth.tex = NULL; }
    if (vpool_put(vt, t)) return;
    if (g_ngarbage == g_garbage_cap) { g_garbage_cap = g_garbage_cap ? g_garbage_cap * 2 : 256; g_garbage = realloc(g_garbage, sizeof *g_garbage * (size_t)g_garbage_cap); }
    g_garbage[g_ngarbage].vt = vt; g_garbage[g_ngarbage++].serial = R.serial + 1;       /* the command buffer being recorded may still name it */
}
static int lvl_(int v, int l) { v >>= l; return v > 0 ? v : 1; }
/* Track O. A temporary image of w x h (one level, one layer, the format of `like`) for an upload into, or a read-back from,
 * an image that is smaller than the game's texture. The command buffer is being recorded; the image goes when it has finished. */
static VTex *rs_temp(VTex *like, int w, int h) {
    VTex *vt = calloc(1, sizeof *vt);
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    VkMemoryRequirements rq;
    vt->magic = 0x56544558; vt->fmt = like->fmt; vt->aspect = like->aspect; vt->w = w; vt->h = h; vt->d = 1; vt->levels = 1; vt->layers = 1; vt->samples = 1;
    vt->bpb = like->bpb; vt->bw = like->bw; vt->bh = like->bh;
    ci.imageType = VK_IMAGE_TYPE_2D; ci.format = vt->fmt; ci.extent.width = (uint32_t)w; ci.extent.height = (uint32_t)h; ci.extent.depth = 1; ci.mipLevels = 1; ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL; ci.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VKC(vkCreateImage(V.device, &ci, NULL, &vt->img));
    vkGetImageMemoryRequirements(V.device, vt->img, &rq);
    vt->mem = vmem_alloc(rq, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
    VKC(vkBindImageMemory(V.device, vt->img, vt->mem.mem, vt->mem.off));
    vt->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    vt->next = g_vtex_all; if (g_vtex_all) g_vtex_all->prev = vt; g_vtex_all = vt;
    R.images_live++;
    if (g_ngarbage == g_garbage_cap) { g_garbage_cap = g_garbage_cap ? g_garbage_cap * 2 : 256; g_garbage = realloc(g_garbage, sizeof *g_garbage * (size_t)g_garbage_cap); }
    g_garbage[g_ngarbage].vt = vt; g_garbage[g_ngarbage++].serial = R.serial + 1;
    return vt;
}
/* PR #8 (stephenjayakar): track O, scale above 1 (supersampling): the present's reduction chain. One linear blit samples 2x2
 * texels per window pixel only when the picture is at most twice the window's size: a larger picture (2.0 in a window smaller
 * than the screen) would lose the samples between and alias. So the picture is first halved, each step a linear blit of
 * exactly 2:1 (the mean of 2x2 texels), until it is at most twice the window; then the usual blit. The images stay from frame
 * to frame; one of another size goes to the garbage list (the frames in flight may still read it). */
static VTex *g_rs_chain[6];
static VTex *rs_chain_image(int i, VTex *like, int w, int h) {
    VTex *vt = g_rs_chain[i];
    if (vt && vt->w == w && vt->h == h && vt->fmt == like->fmt) return vt;
    if (vt) {
        if (g_ngarbage == g_garbage_cap) { g_garbage_cap = g_garbage_cap ? g_garbage_cap * 2 : 256; g_garbage = realloc(g_garbage, sizeof *g_garbage * (size_t)g_garbage_cap); }
        g_garbage[g_ngarbage].vt = vt; g_garbage[g_ngarbage++].serial = R.serial + 1;
    }
    vt = calloc(1, sizeof *vt);
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    VkMemoryRequirements rq;
    vt->magic = 0x56544558; vt->fmt = like->fmt; vt->aspect = VK_IMAGE_ASPECT_COLOR_BIT; vt->w = w; vt->h = h; vt->d = 1; vt->levels = 1; vt->layers = 1; vt->samples = 1;
    vt->bpb = like->bpb; vt->bw = like->bw; vt->bh = like->bh;
    ci.imageType = VK_IMAGE_TYPE_2D; ci.format = vt->fmt; ci.extent.width = (uint32_t)w; ci.extent.height = (uint32_t)h; ci.extent.depth = 1; ci.mipLevels = 1; ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL; ci.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VKC(vkCreateImage(V.device, &ci, NULL, &vt->img));
    vkGetImageMemoryRequirements(V.device, vt->img, &rq);
    vt->mem = vmem_alloc(rq, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
    VKC(vkBindImageMemory(V.device, vt->img, vt->mem.mem, vt->mem.off));
    vt->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    vt->next = g_vtex_all; if (g_vtex_all) g_vtex_all->prev = vt; g_vtex_all = vt;
    R.images_live++;
    return g_rs_chain[i] = vt;
}
/* PR #8 (stephenjayakar): halves the rectangle s4 (x, y, w, h) of *src while it is more than twice dw x dh; *src and s4 then
 * name the last step. The command buffer is being recorded, no pass is open, *src is in TRANSFER_SRC_OPTIMAL. */
static LONG64 g_rs_reduce_steps, g_rs_reduce_skipped;
static void rs_reduce(VTex **src, int s4[4], int dw, int dh) {
    if (s4[2] <= 2 * dw && s4[3] <= 2 * dh) return;
    /* PR #8 review: the steps are linear blits between images of the window texture's format: without blit and linear-filter
     * support for that format the picture goes to the window with the single present blit, as before (counted at exit) */
    if (!fmt_supported((*src)->fmt, VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) { g_rs_reduce_skipped++; return; }
    for (int i = 0; i < 6 && (s4[2] > 2 * dw || s4[3] > 2 * dh); i++) {
        int nw = s4[2] > 2 * dw ? (s4[2] + 1) / 2 : s4[2], nh = s4[3] > 2 * dh ? (s4[3] + 1) / 2 : s4[3];
        VTex *d = rs_chain_image(i, *src, nw, nh);
        VkImageBlit b;
        image_barrier(d->img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        memset(&b, 0, sizeof b);
        b.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; b.srcSubresource.layerCount = 1; b.dstSubresource = b.srcSubresource;
        b.srcOffsets[0].x = s4[0]; b.srcOffsets[0].y = s4[1]; b.srcOffsets[1].x = s4[0] + s4[2]; b.srcOffsets[1].y = s4[1] + s4[3]; b.srcOffsets[1].z = 1;
        b.dstOffsets[1].x = nw; b.dstOffsets[1].y = nh; b.dstOffsets[1].z = 1;
        vkCmdBlitImage(R.cmd, (*src)->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, d->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_LINEAR);
        image_barrier(d->img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        d->layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        *src = d; s4[0] = s4[1] = 0; s4[2] = nw; s4[3] = nh;
        g_rs_reduce_steps++;
    }
}
static VkFilter rs_filter(VTex *vt) { return vt->aspect == VK_IMAGE_ASPECT_COLOR_BIT && fmt_supported(vt->fmt, VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST; }
/* Texels of the game's grid (w x h at `off` of the stream ring, for the rectangle x, y of one level) into a scaled image:
 * through a temporary image of the game's size and a filtered blit. The command buffer is being recorded, no pass is open. */
static void rs_upload(VTex *vt, int level, int layer, uint64_t off, uint32_t rowlen, uint32_t rows, int x, int y, int w, int h) {
    int lw = lvl_(vt->w, level), lh = lvl_(vt->h, level);
    VkBufferImageCopy c;
    VkImageBlit b;
    if (w <= 0 || h <= 0) return;
    if (!fmt_supported(vt->fmt, VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT)) { nvn_vk_missing("resolution scale: an upload into a scaled texture whose format cannot be blitted"); return; }
    VTex *tmp = rs_temp(vt, w, h);
    memset(&c, 0, sizeof c); memset(&b, 0, sizeof b);
    c.bufferOffset = off; c.bufferRowLength = rowlen; c.bufferImageHeight = rows;
    c.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; c.imageSubresource.layerCount = 1;
    c.imageExtent.width = (uint32_t)w; c.imageExtent.height = (uint32_t)h; c.imageExtent.depth = 1;
    vt_layout(tmp, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdCopyBufferToImage(R.cmd, R.ring, tmp->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    vt_layout(tmp, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); vt_layout(vt, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    b.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; b.srcSubresource.layerCount = 1;
    b.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; b.dstSubresource.mipLevel = (uint32_t)level; b.dstSubresource.baseArrayLayer = (uint32_t)layer; b.dstSubresource.layerCount = 1;
    b.srcOffsets[1].x = w; b.srcOffsets[1].y = h; b.srcOffsets[1].z = 1;
    b.dstOffsets[0].x = rs_edge(x, vt->sx, lw); b.dstOffsets[0].y = rs_edge(y, vt->sy, lh); b.dstOffsets[1].x = rs_edge(x + w, vt->sx, lw); b.dstOffsets[1].y = rs_edge(y + h, vt->sy, lh); b.dstOffsets[1].z = 1;
    if (b.dstOffsets[1].x <= b.dstOffsets[0].x || b.dstOffsets[1].y <= b.dstOffsets[0].y) return;
    vkCmdBlitImage(R.cmd, tmp->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, vt->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, rs_filter(vt));
    g_rs_up++;
}
static VTex *g_put_vt;
static uint32_t g_fmt_hist[256];                   /* images made per NVN format (printed with the totals) */
static void bcd_add(VkBuffer src, const void *map, uint64_t off, int codec, VTex *vt, int level, int layer, int w, int h);
static void bcd_flush(void);
static int bcd_codec(int nf);
static void acd_add(VkBuffer src, uint64_t off, int bw, int bh, int srgb, VTex *vt, int level, int layer, int w, int h);
static void acd_flush(void);
static void vt_put(Tex *t, int level, int layer, int w, int h, int d, const void *data, size_t size, int rgba8, int64_t row_stride) {
    VTex *vt = g_put_vt;
    uint8_t *tmp = NULL;
    if (level >= vt->levels) return;
    vt->shadow_ok = 0;                   /* a guest upload lands in vt here: any sampled-while-bound copy of it is stale (issue #41; also covers the rs_upload/vt_layout copies below) */
    if (vt->decode == 3) {                         /* ASTC blocks for astc_decode_vk.comp, in one piece of the ring (a wrap first decodes what is queued) */
        static const uint8_t k_bw[14] = {4, 5, 5, 6, 6, 8, 8, 8, 10, 10, 10, 10, 12, 12}, k_bh[14] = {4, 4, 5, 5, 6, 5, 6, 8, 5, 6, 8, 10, 10, 12};
        const int bi = (t->b.format - 0x79) % 14, bw = bi >= 0 && bi < 14 ? k_bw[bi] : 4, bh = bi >= 0 && bi < 14 ? k_bh[bi] : 4;
        if (vt->is3d || (uint32_t)layer >= (uint32_t)vt->layers) return;      /* (3D falls back to the software decoder in vt_get2) */
        if (size < (size_t)((w + bw - 1) / bw) * (size_t)((h + bh - 1) / bh) * 16) { static int n; if (n++ < 5) printf("nvn_vk: ASTC level %dx%d of %zu bytes: too few for its blocks; not decoded\n", w, h, size); return; }
        if (((R.ring_pos + RING_ALIGN - 1) & ~(uint64_t)(RING_ALIGN - 1)) + size > R.ring_size) acd_flush();
        uint64_t off = ring_raw(data, size);
        pass_end(); cmd_begin();
        acd_add(R.ring, off, bw, bh, t->b.format >= 0x87, vt, level, layer, w, h);
        R.upload_bytes += (LONG64)size;
        return;
    }
    if (vt->decode == 2) {                         /* BC blocks for bc_decode.comp, in one piece of the ring (a wrap first decodes what is queued) */
        int codec = bcd_codec(t->b.format), bpb = codec == 1 || codec == 2 || codec == 5 || codec == 6 ? 8 : 16;
        if (vt->is3d || (uint32_t)layer >= (uint32_t)vt->layers) { if (vt->is3d) nvn_vk_missing("a 3D BC texture on a GPU without BC textures"); return; }
        if (size < (size_t)((w + 3) / 4) * (size_t)((h + 3) / 4) * (size_t)bpb) { static int n; if (n++ < 5) printf("nvn_vk: BC level %dx%d of %zu bytes: too few for its blocks; not decoded\n", w, h, size); return; }
        if (((R.ring_pos + RING_ALIGN - 1) & ~(uint64_t)(RING_ALIGN - 1)) + size > R.ring_size) bcd_flush();
        uint64_t off = ring_raw(data, size);
        pass_end(); cmd_begin();
        bcd_add(R.ring, R.ring_mem.map, off, codec, vt, level, layer, w, h);
        R.upload_bytes += (LONG64)size;
        return;
    }
    if (vt->expand && !rgba8) {                    /* 3 components -> 4, the fourth is one */
        static const uint8_t csize[12] = {1, 1, 1, 1, 2, 2, 2, 2, 2, 4, 4, 4};
        static const uint32_t one[12] = {255, 127, 1, 1, 0x3C00, 65535, 32767, 1, 1, 0x3F800000, 1, 1};
        int cs = csize[vt->expand - 1];
        size_t n = (size_t)w * h * d, stride = row_stride ? (size_t)row_stride : (size_t)w * 3 * cs;
        tmp = malloc(n * 4 * cs);
        for (size_t y = 0; y < (size_t)h * d; y++)
            for (size_t x = 0; x < (size_t)w; x++) { uint8_t *o = tmp + (y * w + x) * 4 * cs; memcpy(o, (const uint8_t *)data + y * stride + x * 3 * cs, 3 * (size_t)cs); memcpy(o + 3 * cs, &one[vt->expand - 1], (size_t)cs); }
        data = tmp; size = n * 4 * cs; row_stride = 0;
    }
    uint64_t off = ring_raw(data, size);           /* may submit what was recorded so far */
    free(tmp);
    pass_end(); cmd_begin();
    if (vt->rs) {                                  /* track O: the texture's own memory holds the game's size */
        if (!vt->is3d && (uint32_t)layer < (uint32_t)vt->layers) rs_upload(vt, level, layer, off, row_stride && vt->bpb ? (uint32_t)(row_stride / vt->bpb) : 0, 0, 0, t->up_y, w, h);
        R.upload_bytes += (LONG64)size;
        return;
    }
    vt_layout(vt, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy c;
    memset(&c, 0, sizeof c);
    c.bufferOffset = off;
    if (row_stride && vt->bpb) c.bufferRowLength = (uint32_t)(row_stride / vt->bpb);
    c.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; c.imageSubresource.mipLevel = (uint32_t)level; c.imageSubresource.baseArrayLayer = vt->is3d ? 0 : (uint32_t)layer; c.imageSubresource.layerCount = 1;
    c.imageOffset.y = t->up_y;
    c.imageExtent.width = (uint32_t)w; c.imageExtent.height = (uint32_t)h; c.imageExtent.depth = (uint32_t)(vt->is3d ? d : 1);
    if (!vt->is3d && (uint32_t)layer >= (uint32_t)vt->layers) return;
    CKPT_OP("upload (image, level, layer, w)", vt->img, level, layer, w);
    vkCmdCopyBufferToImage(R.cmd, R.ring, vt->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    R.upload_bytes += (LONG64)size;
}
/* ---- GPUs without BC textures (the drivers of most Android handhelds; SSBU_VK_NO_BC=1: any GPU, a test): BC1-BC5 and BC7
 * textures are RGBA8 images (BC4 / BC5 SNORM: R8G8B8A8_SNORM; VTex.decode = 2) whose blocks bc_decode.comp decodes: a level's
 * blocks go into the stream ring as they would go into a BC image, one dispatch writes the texels of the queued levels into
 * g_bcd_buf, and they are copied into the levels. A texture's levels are one dispatch (vt_get2), a compressed render target's
 * level another (bc_rt_flush). Decoded on the CPU, the blocks would cost the render thread what ASTC did on desktop GPUs
 * (nvn_gl_astc.c: 100-460 ms at a scene change). */
#include "bc_decode_spv.h"
static VkDescriptorSet set_alloc(VkDescriptorSetLayout layout);
static VkPipeline g_bcd_pipe;
static VkPipelineLayout g_bcd_pl;
static VkDescriptorSetLayout g_bcd_dl;
static VkBuffer g_bcd_buf;
static VMem g_bcd_mem;
#define BCD_TEXELS ((uint32_t)4 << 20)             /* g_bcd_buf: 16 MB of texels; a larger level goes in parts (block rows) */
static uint32_t g_bcd_lv[64][8];                   /* bc_decode.comp's level table (the first word: a byte offset in g_bcd_src until bcd_flush) */
static uint64_t g_bcd_off[64];
static struct { VTex *vt; int level, layer, y, w, h; uint32_t texel; } g_bcd_cp[64];
static int g_bcd_n;
static uint32_t g_bcd_texels, g_bcd_wgs;
static VkBuffer g_bcd_src;
static uint64_t g_bcd_lo, g_bcd_hi;                /* the part of g_bcd_src the queued levels read */
static LONG64 g_bcd_levels, g_bcd_dispatches;
static const uint8_t *g_bcd_map;                  /* g_bcd_src as the CPU sees it (bcd_check) */
static int bcd_codec(int nf) {                     /* bc_decode.comp's codec of an NVN format (0x41-0x4E) */
    static const uint8_t c[14] = {1, 2, 3, 4, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9};
    return nf >= 0x41 && nf <= 0x4E ? c[nf - 0x41] : 0;
}
/* TEST ONLY, SSBU_VK_BCD_CHECK=1: the first 3000 levels decoded on the GPU are waited for and compared with tex_decode.c's
 * decode of the same blocks (SNORM: the CPU's bytes are biased by 128; one step of difference allowed there). */
static void bcd_check(int n) {
    static const uint16_t fmt[10] = {0, 0x41, 0x42, 0x43, 0x44, 0x49, 0x4A, 0x4B, 0x4C, 0x4D};
    static LONG64 checked, bad, bad_codec[10];
    static uint8_t *ref;
    static size_t cap;
    if (checked >= 3000) return;
    cmd_wait_all(); cmd_begin();
    for (int i = 0; i < n; i++) {
        const uint32_t *l = g_bcd_lv[i], w = l[2], h = l[3], codec = l[7];
        const uint8_t *got = (const uint8_t *)g_bcd_mem.map + (size_t)l[4] * 4;
        if ((size_t)w * h * 4 > cap) { cap = (size_t)w * h * 4; ref = realloc(ref, cap); }
        tex_decode_rgba8(fmt[codec], g_bcd_map + g_bcd_off[i], (int)w, (int)h, ref);
        LONG64 diff = 0;
        for (size_t k = 0; k < (size_t)w * h * 4; k++) {
            int d = codec == 6 || codec == 8 ? (int)(int8_t)got[k] - ((int)ref[k] - 128) : (int)got[k] - (int)ref[k];
            diff += d > (codec == 6 || codec == 8) || d < -(codec == 6 || codec == 8);
        }
        if (diff && bad_codec[codec]++ < 3) printf("nvn_vk: BCD CHECK: codec %u level %ux%u: %lld bytes differ from the CPU decode\n", codec, w, h, (long long)diff);
        bad += diff != 0; checked++;
        if (checked == 3000 || (checked % 500) == 0) printf("nvn_vk: BCD CHECK: %lld levels compared, %lld differ\n", (long long)checked, (long long)bad);
    }
}
static int bcd_check_on(void) { static int on = -1; if (on < 0) on = getenv("SSBU_VK_BCD_CHECK") && atoi(getenv("SSBU_VK_BCD_CHECK")); return on; }
static void bcd_add(VkBuffer src, const void *map, uint64_t off, int codec, VTex *vt, int level, int layer, int w, int h) {
    const uint32_t bpb = codec == 1 || codec == 2 || codec == 5 || codec == 6 ? 8 : 16, bpr = (uint32_t)(w + 3) / 4;
    const int rows = (h + 3) / 4, per = (int)(BCD_TEXELS / (bpr * 16));
    for (int r0 = 0; r0 < rows; r0 += per) {
        const int nr = rows - r0 < per ? rows - r0 : per, th = h - r0 * 4 < nr * 4 ? h - r0 * 4 : nr * 4;
        const uint32_t texels = (uint32_t)w * (uint32_t)th, nblk = (uint32_t)nr * bpr;
        const uint64_t s = off + (uint64_t)r0 * bpr * bpb, e = s + (uint64_t)nblk * bpb;
        if (g_bcd_n && (g_bcd_n == 64 || src != g_bcd_src || g_bcd_texels + texels > BCD_TEXELS)) bcd_flush();
        if (!g_bcd_n) { g_bcd_src = src; g_bcd_map = map; g_bcd_lo = s; g_bcd_hi = e; }
        if (s < g_bcd_lo) g_bcd_lo = s;
        if (e > g_bcd_hi) g_bcd_hi = e;
        uint32_t *l = g_bcd_lv[g_bcd_n];
        g_bcd_off[g_bcd_n] = s;
        l[1] = bpr; l[2] = (uint32_t)w; l[3] = (uint32_t)th; l[4] = g_bcd_texels; l[5] = g_bcd_wgs; l[6] = nblk; l[7] = (uint32_t)codec;
        g_bcd_cp[g_bcd_n].vt = vt; g_bcd_cp[g_bcd_n].level = level; g_bcd_cp[g_bcd_n].layer = layer; g_bcd_cp[g_bcd_n].y = r0 * 4;
        g_bcd_cp[g_bcd_n].w = w; g_bcd_cp[g_bcd_n].h = th; g_bcd_cp[g_bcd_n].texel = g_bcd_texels;
        g_bcd_texels += texels; g_bcd_wgs += (nblk + 63) / 64; g_bcd_n++; g_bcd_levels++;
    }
}
static void bcd_flush(void) {                      /* (no pass open) decodes the queued levels into their images */
    if (!g_bcd_n) return;
    if (!g_bcd_pipe) {
        VkDescriptorSetLayoutBinding b[3];
        VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 4};
        VkPipelineLayoutCreateInfo pi = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        memset(b, 0, sizeof b);
        for (int i = 0; i < 3; i++) { b[i].binding = (uint32_t)i; b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; b[i].descriptorCount = 1; b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT; }
        li.bindingCount = 3; li.pBindings = b;
        VKC(vkCreateDescriptorSetLayout(V.device, &li, NULL, &g_bcd_dl));
        pi.setLayoutCount = 1; pi.pSetLayouts = &g_bcd_dl; pi.pushConstantRangeCount = 1; pi.pPushConstantRanges = &pr;
        VKC(vkCreatePipelineLayout(V.device, &pi, NULL, &g_bcd_pl));
        mi.codeSize = sizeof k_bc_decode_spv; mi.pCode = k_bc_decode_spv;
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.pName = "main"; ci.layout = g_bcd_pl;
        VKC(vkCreateShaderModule(V.device, &mi, NULL, &ci.stage.module));
        VKC(vkCreateComputePipelines(V.device, VK_NULL_HANDLE, 1, &ci, NULL, &g_bcd_pipe));
        vkDestroyShaderModule(V.device, ci.stage.module, NULL);
        g_bcd_buf = vbuf_new((uint64_t)BCD_TEXELS * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &g_bcd_mem);
    }
    const int n = g_bcd_n;
    const uint64_t lo = g_bcd_lo & ~(V.props.limits.minStorageBufferOffsetAlignment - 1);
    for (int i = 0; i < n; i++) g_bcd_lv[i][0] = (uint32_t)((g_bcd_off[i] - lo) / 4);
    g_bcd_n = 0;
    const uint64_t toff = ring_raw(g_bcd_lv, (uint64_t)n * sizeof g_bcd_lv[0]);      /* may submit: none of the queued work is recorded yet */
    pass_end(); cmd_begin();
    VkDescriptorSet set = set_alloc(g_bcd_dl);
    VkDescriptorBufferInfo bi[3] = {{g_bcd_src, lo, g_bcd_hi - lo}, {R.ring, toff, (uint64_t)n * sizeof g_bcd_lv[0]}, {g_bcd_buf, 0, VK_WHOLE_SIZE}};
    VkWriteDescriptorSet w[3];
    memset(w, 0, sizeof w);
    for (int i = 0; i < 3; i++) { w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = set; w[i].dstBinding = (uint32_t)i; w[i].descriptorCount = 1; w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w[i].pBufferInfo = &bi[i]; }
    vkUpdateDescriptorSets(V.device, 3, w, 0, NULL);
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};      /* the last copies out of g_bcd_buf (and into a compressed render target's buffer) first */
    mb.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(R.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    const uint32_t nl = (uint32_t)n;
    vkCmdBindPipeline(R.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_bcd_pipe);
    vkCmdBindDescriptorSets(R.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_bcd_pl, 0, 1, &set, 0, NULL);
    vkCmdPushConstants(R.cmd, g_bcd_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &nl);
    vkCmdDispatch(R.cmd, g_bcd_wgs, 1, 1);
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(R.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    for (int i = 0; i < n; i++) {
        VTex *vt = g_bcd_cp[i].vt;
        VkBufferImageCopy c;
        memset(&c, 0, sizeof c);
        c.bufferOffset = (uint64_t)g_bcd_cp[i].texel * 4;
        c.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; c.imageSubresource.mipLevel = (uint32_t)g_bcd_cp[i].level;
        c.imageSubresource.baseArrayLayer = (uint32_t)g_bcd_cp[i].layer; c.imageSubresource.layerCount = 1;
        c.imageOffset.y = g_bcd_cp[i].y; c.imageExtent.width = (uint32_t)g_bcd_cp[i].w; c.imageExtent.height = (uint32_t)g_bcd_cp[i].h; c.imageExtent.depth = 1;
        vt_layout(vt, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdCopyBufferToImage(R.cmd, g_bcd_buf, vt->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    }
    g_bcd_texels = g_bcd_wgs = 0; g_bcd_dispatches++;
    if (bcd_check_on()) bcd_check(n);
}
/* ASTC textures decoded on the GPU (GPUs without ASTC textures; SSBU_VK_GPU_ASTC=0: the software decoder, decode 1):
 * the blocks of a level go into the stream ring as read, one dispatch of astc_decode_vk.comp (the port of
 * tex_decode.c's astc_block, as in nvn_gl_astc.c) writes the texels of the queued levels into g_acd_buf, and they
 * are copied into the levels. Flushed per texture at the end of its read in vt_get2, as bc_decode is, so the texels
 * are in place before the draw that samples them. Measured without it (2026-12-14 profile, SSBU_VK_TEXDIAG=1): ASTC
 * reads cost 1.1-2.0 s per 300-frame load interval on the render thread (frame 983 alone: 378 textures, 248 ms at
 * their use); with it the read is a deswizzle and a ring copy. An ASTC texture is never a render target (a compressed
 * format, so the image needs no attachment usage and no block copy-back is kept, as with decode 1).
 * TEST ONLY, SSBU_VK_ACD_CHECK=1: the first 3000 levels queued are also decoded in software and compared. */
#include "astc_decode_vk_spv.h"
static VkPipeline g_acd_pipe;
static VkPipelineLayout g_acd_pl;
static VkDescriptorSetLayout g_acd_dl;
static VkBuffer g_acd_buf;
static VMem g_acd_mem;
#define ACD_TEXELS ((uint32_t)4 << 20)             /* g_acd_buf: 16 MB of texels; a larger level goes in block-row parts */
static int32_t g_acd_lv[64][12];                   /* per queued part (the shader's lv[3l..3l+2]) */
static uint64_t g_acd_off[64];                     /* the part's first block: its byte offset in the ring (lv[6] is fixed at the flush) */
static struct { VTex *vt; int level, layer, y, w, h; uint32_t texel; } g_acd_cp[64];
static int g_acd_n;
static uint32_t g_acd_texels, g_acd_wgs;
static VkBuffer g_acd_src;
static uint64_t g_acd_lo, g_acd_hi;                /* the part of the ring the queued blocks read */
static LONG64 g_acd_levels, g_acd_dispatches;
static void acd_add(VkBuffer src, uint64_t off, int bw, int bh, int srgb, VTex *vt, int level, int layer, int w, int h) {
    const int bpr = (w + bw - 1) / bw, rows = (h + bh - 1) / bh;
    int per = (int)(ACD_TEXELS / ((uint32_t)w * (uint32_t)bh));      /* block rows that fit the texel buffer */
    if (per < 1) per = 1;
    for (int r0 = 0; r0 < rows; r0 += per) {
        const int nr = rows - r0 < per ? rows - r0 : per, th = h - r0 * bh < nr * bh ? h - r0 * bh : nr * bh;
        const uint32_t texels = (uint32_t)w * (uint32_t)th, nblk = (uint32_t)nr * (uint32_t)bpr;
        const uint64_t s = off + (uint64_t)r0 * (uint64_t)bpr * 16, e = s + (uint64_t)nblk * 16;
        if (g_acd_n && (g_acd_n == 64 || src != g_acd_src || g_acd_texels + texels > ACD_TEXELS)) acd_flush();
        if (!g_acd_n) { g_acd_src = src; g_acd_lo = s; g_acd_hi = e; }
        if (s < g_acd_lo) g_acd_lo = s;
        if (e > g_acd_hi) g_acd_hi = e;
        int32_t *l = g_acd_lv[g_acd_n];
        l[0] = w; l[1] = th; l[2] = bpr; l[3] = nr;
        l[4] = (int32_t)g_acd_wgs; l[5] = (int32_t)nblk; l[6] = 0; l[7] = (int32_t)g_acd_texels;
        l[8] = bw; l[9] = bh; l[10] = srgb; l[11] = 0;
        g_acd_off[g_acd_n] = s;
        g_acd_cp[g_acd_n].vt = vt; g_acd_cp[g_acd_n].level = level; g_acd_cp[g_acd_n].layer = layer; g_acd_cp[g_acd_n].y = r0 * bh;
        g_acd_cp[g_acd_n].w = w; g_acd_cp[g_acd_n].h = th; g_acd_cp[g_acd_n].texel = g_acd_texels;
        g_acd_texels += texels; g_acd_wgs += (nblk + 63) / 64; g_acd_n++; g_acd_levels++;
    }
}
static void acd_check(int n) {
    static int on = -1;
    if (on < 0) on = getenv("SSBU_VK_ACD_CHECK") && atoi(getenv("SSBU_VK_ACD_CHECK"));
    if (!on) return;
    static LONG64 checked, bad, bad_fmt[256];
    static uint8_t *ref;
    static size_t cap;
    if (checked >= 3000) return;
    cmd_wait_all(); cmd_begin();
    for (int i = 0; i < n; i++) {
        const int w = g_acd_cp[i].w, h = g_acd_cp[i].h;
        const uint8_t *got = (const uint8_t *)g_acd_mem.map + (size_t)g_acd_cp[i].texel * 4;
        if ((size_t)w * (size_t)h * 4 > cap) { cap = (size_t)w * (size_t)h * 4; ref = realloc(ref, cap); }
        tex_decode_rgba8(g_acd_cp[i].vt->t->b.format, (const uint8_t *)R.ring_mem.map + g_acd_off[i], w, h, ref);
        LONG64 diff = 0;
        for (size_t k = 0; k < (size_t)w * (size_t)h * 4; k += 4) if (memcmp(got + k, ref + k, 4)) diff++;
        if (diff && bad_fmt[g_acd_cp[i].vt->t->b.format & 255]++ < 3) printf("nvn_vk: ACD CHECK: %dx%d format 0x%x level %d y %d: %lld texels differ (first bytes gpu %02x %02x %02x %02x cpu %02x %02x %02x %02x)\n",
            w, h, g_acd_cp[i].vt->t->b.format, g_acd_cp[i].level, g_acd_cp[i].y, (long long)diff, got[0], got[1], got[2], got[3], ref[0], ref[1], ref[2], ref[3]);
        bad += diff; checked++;
    }
    if (checked == 3000 || (checked % 500) == 0) printf("nvn_vk: ACD CHECK: %lld levels compared, %lld texels differ\n", (long long)checked, (long long)bad);
}
static void acd_flush(void) {                      /* (no pass open) decodes the queued levels into their images */
    if (!g_acd_n) return;
    if (!g_acd_pipe) {
        VkDescriptorSetLayoutBinding b[3];
        VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        VkPushConstantRange pr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, 4};
        VkPipelineLayoutCreateInfo pi = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        memset(b, 0, sizeof b);
        for (int i = 0; i < 3; i++) { b[i].binding = (uint32_t)i; b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; b[i].descriptorCount = 1; b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT; }
        li.bindingCount = 3; li.pBindings = b;
        VKC(vkCreateDescriptorSetLayout(V.device, &li, NULL, &g_acd_dl));
        pi.setLayoutCount = 1; pi.pSetLayouts = &g_acd_dl; pi.pushConstantRangeCount = 1; pi.pPushConstantRanges = &pr;
        VKC(vkCreatePipelineLayout(V.device, &pi, NULL, &g_acd_pl));
        mi.codeSize = sizeof k_astc_decode_vk_spv; mi.pCode = k_astc_decode_vk_spv;
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.pName = "main"; ci.layout = g_acd_pl;
        VKC(vkCreateShaderModule(V.device, &mi, NULL, &ci.stage.module));
        VKC(vkCreateComputePipelines(V.device, VK_NULL_HANDLE, 1, &ci, NULL, &g_acd_pipe));
        vkDestroyShaderModule(V.device, ci.stage.module, NULL);
        g_acd_buf = vbuf_new((uint64_t)ACD_TEXELS * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &g_acd_mem);
    }
    const int n = g_acd_n;
    const uint64_t lo = g_acd_lo & ~(V.props.limits.minStorageBufferOffsetAlignment - 1);
    for (int i = 0; i < n; i++) g_acd_lv[i][6] = (int32_t)((g_acd_off[i] - lo) / 16);
    g_acd_n = 0;
    const uint64_t toff = ring_raw(g_acd_lv, (uint64_t)n * sizeof g_acd_lv[0]);      /* may submit: none of the queued work is recorded yet */
    pass_end(); cmd_begin();
    VkDescriptorSet set = set_alloc(g_acd_dl);
    VkDescriptorBufferInfo bi[3] = {{g_acd_src, lo, g_acd_hi - lo}, {R.ring, toff, (uint64_t)n * sizeof g_acd_lv[0]}, {g_acd_buf, 0, VK_WHOLE_SIZE}};
    VkWriteDescriptorSet w[3];
    memset(w, 0, sizeof w);
    for (int i = 0; i < 3; i++) { w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = set; w[i].dstBinding = (uint32_t)i; w[i].descriptorCount = 1; w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w[i].pBufferInfo = &bi[i]; }
    vkUpdateDescriptorSets(V.device, 3, w, 0, NULL);
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};      /* the last copies out of g_acd_buf first */
    mb.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(R.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    const uint32_t nl = (uint32_t)n;
    vkCmdBindPipeline(R.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_acd_pipe);
    vkCmdBindDescriptorSets(R.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_acd_pl, 0, 1, &set, 0, NULL);
    vkCmdPushConstants(R.cmd, g_acd_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &nl);
    vkCmdDispatch(R.cmd, g_acd_wgs, 1, 1);
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(R.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    for (int i = 0; i < n; i++) {
        VTex *vt = g_acd_cp[i].vt;
        VkBufferImageCopy c;
        memset(&c, 0, sizeof c);
        c.bufferOffset = (uint64_t)g_acd_cp[i].texel * 4;
        c.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; c.imageSubresource.mipLevel = (uint32_t)g_acd_cp[i].level;
        c.imageSubresource.baseArrayLayer = (uint32_t)g_acd_cp[i].layer; c.imageSubresource.layerCount = 1;
        c.imageOffset.y = g_acd_cp[i].y; c.imageExtent.width = (uint32_t)g_acd_cp[i].w; c.imageExtent.height = (uint32_t)g_acd_cp[i].h; c.imageExtent.depth = 1;
        vt_layout(vt, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdCopyBufferToImage(R.cmd, g_acd_buf, vt->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    }
    g_acd_texels = g_acd_wgs = 0; g_acd_dispatches++;
    acd_check(n);
}
/* Copy-backs of such textures (issue #12's face paint: a BC1 texture copied into memory the CPU reads, saved from there):
 * the image holds texels, so the blocks the GPU wrote (a compressed render target's level, a copy) are kept in VTex.bk too. */
static uint64_t bk_level(VTex *vt, int level, uint64_t *size) {      /* level's offset in bk (layer 0's levels, packed) */
    const int codec = bcd_codec(vt->t->b.format), bpb = codec == 1 || codec == 2 || codec == 5 || codec == 6 ? 8 : 16;
    uint64_t off = 0;
    for (int l = 0;; l++) {
        *size = (uint64_t)((lvl_(vt->w, l) + 3) / 4) * (uint64_t)((lvl_(vt->h, l) + 3) / 4) * (uint64_t)bpb;
        if (l == level) return off;
        off += *size;
    }
}
static VkBuffer bk_get(VTex *vt) {
    if (!vt->bk) { uint64_t n, off = bk_level(vt, vt->levels - 1, &n); vt->bk = vbuf_new(off + n, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &vt->bk_mem); }
    return vt->bk;
}
static void bk_put(VTex *vt, int level, VkBuffer src, uint64_t off) {      /* (no pass open) level's blocks from src into bk */
    uint64_t n, at = bk_level(vt, level, &n);
    VkBufferCopy c = {off, at, n};
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(R.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    vkCmdCopyBuffer(R.cmd, src, bk_get(vt), 1, &c);
    vt->bk_ok |= 1u << level;
}
static struct { int level; uint8_t *p; size_t n; } g_bkcap;
static void bk_capture(Tex *t, int level, int layer, int w, int h, int d, const void *data, size_t size, int rgba8, int64_t row_stride) {
    (void)t; (void)w; (void)h; (void)d; (void)rgba8; (void)row_stride;
    if (level == g_bkcap.level && layer == 0 && !g_bkcap.p && (g_bkcap.p = malloc(size)) != NULL) { memcpy(g_bkcap.p, data, size); g_bkcap.n = size; }
}
/* (no pass open) A copy into such a texture: its blocks follow when it is a whole level of layer 0 in the same format (the face
 * paint's copy), from the source's bk or, when the GPU has not written the source, from its memory. */
static void bk_copy(Tex *s, const View *sv, const int *sr, Tex *d, const View *dv, const int *dr) {
    VTex *vs = s->vk, *vd = d->vk;
    const int sl = (sv->set & 0x81) == 0x81 ? sv->lvl0 : 0, dl = (dv->set & 0x81) == 0x81 ? dv->lvl0 : 0;
    if ((dv->set & 0x82) == 0x82 && dv->lay0) return;
    vd->bk_ok &= ~(1u << dl);
    if (!vs || vs->decode != 2 || s->b.format != d->b.format || ((sv->set & 0x82) == 0x82 && sv->lay0) || sr[0] || sr[1] || dr[0] || dr[1] ||
        sr[3] != lvl_(vs->w, sl) || sr[4] != lvl_(vs->h, sl) || dr[3] != sr[3] || dr[4] != sr[4] || lvl_(vd->w, dl) != sr[3] || lvl_(vd->h, dl) != sr[4]) return;
    if (vs->bk_ok >> sl & 1) { uint64_t n, off = bk_level(vs, sl, &n); bk_put(vd, dl, vs->bk, off); return; }
    if (s->gpu_written || s->b.packaged) return;
    g_bkcap.level = sl; g_bkcap.p = NULL;
    if (nvn_front_tex_read(s, 0, bk_capture) && g_bkcap.p) { uint64_t off = ring_raw(g_bkcap.p, g_bkcap.n); pass_end(); cmd_begin(); bk_put(vd, dl, R.ring, off); }
    free(g_bkcap.p); g_bkcap.p = NULL;
}
/* The image of a texture: made at first use, and holding what the guest memory holds (unless the GPU wrote it). */
/* Session 8: textures made and read AHEAD of their first draw (tex_ahead, below), and what is still made at a draw. */
static LONG64 g_ta_n, g_ta_bytes, g_ta_tk, g_ta_max_tk, g_late_n, g_late_tk, g_late_fight_n, g_late_fight_tk, g_up_fr_tk, g_up_fr_bytes;
static int g_up_fr_n, g_ta_inside;
/* SSBU_VK_TEXDIAG=1: render-thread-only aggregates (by NVN format) of texture
 * image makes and source reads, split into made-ahead (tex_ahead) and at-the-use
 * (late) time. The old per-texture table capped at the first 64 textures seen,
 * which boot fills before any scene loads; per-format aggregates cover every
 * texture. No texture behavior is affected. ASTC formats are 0x79..0x94, BC
 * formats 0x41..0x4e (see tex_vkfmt's decode classes). */
typedef struct { LONG64 makes, reads, make_tk, read_tk, late_tk, bytes; } TexDiag;
static TexDiag g_texdiag[256];
static int g_texdiag_on = -1;
static TexDiag *texdiag_entry(Tex *t) {
    if (g_texdiag_on < 0) g_texdiag_on = getenv("SSBU_VK_TEXDIAG") && atoi(getenv("SSBU_VK_TEXDIAG"));
    return g_texdiag_on ? &g_texdiag[t->b.format & 255] : NULL;
}
static void texdiag_report(const char *period) {
    if (!g_texdiag_on) return;
    LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
    double k = 1000.0 / (double)fq.QuadPart;
    static LONG64 last_late, last_ta;
    printf("nvn_vk_texdiag: %s; per-format makes/reads (interval totals; late = at the use, not ahead): late %.2f ms in interval, ahead so far %lld textures\n",
           period, (double)(g_late_tk - last_late) * k, (long long)g_ta_n);
    last_late = g_late_tk; last_ta = g_ta_n;
    for (int rank = 0; rank < 10; rank++) {
        int best = -1;
        for (int i = 0; i < 256; i++) if ((g_texdiag[i].makes || g_texdiag[i].reads) && (best < 0 || g_texdiag[i].read_tk + g_texdiag[i].make_tk > g_texdiag[best].read_tk + g_texdiag[best].make_tk)) best = i;   /* emitted entries are zeroed below */
        if (best < 0) break;
        TexDiag *d = &g_texdiag[best];
        printf("nvn_vk_texdiag: fmt=0x%x makes=%lld %.3fms reads=%lld %.3fms late=%.3fms bytes=%.0fKB\n",
               best, (long long)d->makes, (double)d->make_tk * k,
               (long long)d->reads, (double)d->read_tk * k, (double)d->late_tk * k, (double)d->bytes / 1024.0);
        d->makes = d->reads = d->make_tk = d->read_tk = d->late_tk = d->bytes = 0;   /* emitted: zeroed, so next rank picks the next largest */
    }
}
static volatile LONG g_in_fight;                   /* nvn_vk_m4.c (included further down) */
static void alias_inherit_vk(Tex *t);
static VTex *vt_get2(Tex *t, int sync) {
    VTex *vt = t->vk;
    const int made = !vt;
    LONG64 tu0 = 0, ub0 = R.upload_bytes;
    TexDiag *td = texdiag_entry(t);
    if (!vt) {
        tu0 = tk();
        TexBuilder *b = &t->b;
        Fmt f;
        VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        vt = calloc(1, sizeof *vt);
        vt->magic = 0x56544558; vt->t = t;
        vt->fmt = tex_vkfmt(b->format, &vt->expand, &vt->decode);
        if (!vt->fmt || !nvn_front_fmt(b->format, &f)) { static char msg[80]; snprintf(msg, sizeof msg, "texture format 0x%x", b->format); nvn_vk_missing(msg); vt->fmt = VK_FORMAT_R8G8B8A8_UNORM; nvn_front_fmt(0x25, &f); }
        vt->bpb = vt->decode ? 4 : vt->expand ? f.bpb / 3 * 4 : f.bpb; vt->bw = vt->decode ? 1 : f.bw; vt->bh = vt->decode ? 1 : f.bh;
        vt->aspect = fmt_aspect(vt->fmt);
        vt->w = b->width > 0 ? b->width : 1; vt->h = b->height > 0 ? b->height : 1; vt->d = b->depth > 0 ? b->depth : 1;
        vt->levels = nvn_front_tex_levels(t); vt->layers = nvn_front_tex_layers(t); vt->samples = b->samples > 1 ? b->samples : 1; vt->is3d = b->target == 2;
        if (b->target == 0 || b->target == 3) { ci.imageType = VK_IMAGE_TYPE_1D; vt->h = 1; if (b->target == 3) vt->layers = b->height > 0 && b->depth <= 1 ? b->height : vt->layers; }
        else ci.imageType = vt->is3d ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
        if (RSX_ON && (((b->target == 1 || b->target == 5) && vt->layers == 1) || b->target == 4) && !vt->decode && rs_screen_class(vt->w, vt->h) && !(rs_ui_native() && wintex_is(t)) &&      /* (target 4, an array: drawn with a scaled depth target) */
            (vt->aspect != VK_IMAGE_ASPECT_COLOR_BIT || (f.kind != 4 && fmt_supported(vt->fmt, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)))) {      /* track O: a screen-class target */
            int gw = vt->w, gh = vt->h, lv = 1;
            vt->w = (int)((float)gw * rs_scale() * vk_wide_k() + 0.5f); vt->h = (int)((float)gh * rs_scale() + 0.5f);
            if (vt->w < 1) vt->w = 1; if (vt->h < 1) vt->h = 1;
            vt->rs = 1; vt->sx = (float)vt->w / (float)gw; vt->sy = (float)vt->h / (float)gh;
            while ((vt->w >> lv) || (vt->h >> lv)) lv++;
            if (vt->levels > lv) vt->levels = lv;
            g_rs_images++;
        }
        ci.format = vt->fmt; ci.extent.width = (uint32_t)vt->w; ci.extent.height = (uint32_t)vt->h; ci.extent.depth = (uint32_t)(vt->is3d ? vt->d : 1);
        ci.mipLevels = (uint32_t)vt->levels; ci.arrayLayers = (uint32_t)(vt->is3d ? 1 : vt->layers); ci.samples = (VkSampleCountFlagBits)vt->samples; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        int can_color = vt->aspect == VK_IMAGE_ASPECT_COLOR_BIT && f.kind != 4 && !vt->decode && fmt_supported(vt->fmt, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT);
        if (can_color) ci.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        if (vt->aspect != VK_IMAGE_ASPECT_COLOR_BIT) ci.usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        if (vt->aspect == VK_IMAGE_ASPECT_COLOR_BIT) ci.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
        if (vt->is3d && can_color) ci.flags |= VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;      /* a slice as a render target: a 2D view of it */
        if (ci.imageType == VK_IMAGE_TYPE_2D && vt->w == vt->h && vt->layers >= 6 && vt->samples == 1) ci.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
        ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        vt->nfmt = b->format;
        int same_mem = 0;
        VTex *pooled = can_color || vt->aspect != VK_IMAGE_ASPECT_COLOR_BIT ? vpool_take(&ci, vt, t, &same_mem) : NULL;
        if (pooled) {                              /* the image, its memory and its views stay; all else as just worked out */
            free(vt);
            vt = pooled; vt->t = t; vt->shadow_ok = 0; vt->bk_ok = 0; vt->feedback = 0;
            t->vk = vt;
        } else {
        VkResult r = vkCreateImage(V.device, &ci, NULL, &vt->img);
        if (r != VK_SUCCESS) vkd_fail("vkCreateImage (NVN format 0x%x -> %d, target %d, %dx%dx%d, %d levels, %d layers, %d samples): %s", b->format, (int)vt->fmt, b->target, vt->w, vt->h, vt->d, vt->levels, vt->layers, vt->samples, vk_result_name(r));
        VkMemoryRequirements rq;
        vkGetImageMemoryRequirements(V.device, vt->img, &rq);
        if (vt->rs) g_rs_bytes += (LONG64)rq.size;      /* PR #8 review: what the scaled images take (0 at scale 1.0: vt->rs is never set) */
        vt->mem = vmem_alloc(rq, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
        VKC(vkBindImageMemory(V.device, vt->img, vt->mem.mem, vt->mem.off));
        vt->layout = VK_IMAGE_LAYOUT_UNDEFINED;
        vt->ci_type = (uint32_t)ci.imageType; vt->ci_usage = ci.usage; vt->ci_flags = ci.flags;
        vt->next = g_vtex_all; if (g_vtex_all) g_vtex_all->prev = vt; g_vtex_all = vt;
        t->vk = vt;
        R.images++; R.images_live++; nvn_front_count(5, 1);
        g_fmt_hist[b->format & 255]++;
        }
        {   static int il = -1; if (il < 0) { const char *e = getenv("SSBU_VK_IMGLOG"); il = e ? atoi(e) : 0; }      /* TEST: every image made (value matters: =0 is off, as a launcher would expect) */
            if (il) printf("imglog: frame %lld fmt 0x%x target %d %dx%dx%d levels %d layers %d samples %d mem %p guest %llx rt_tick %lld alias %d\n", (long long)nvn_front_frame_next(), b->format, b->target, vt->w, vt->h, vt->d, vt->levels, vt->layers, vt->samples, (void *)t->mem, (unsigned long long)t->guest, t->rt_tick, t->alias_from != NULL); }
        if (bdlog_on() && bd_tex(t)) printf("bdlog: frame %lld made mem %p guest %llx pooled %d same_mem %d rt %lld at %lld gw %d target %d levels %d layers %d rs %d\n", (long long)nvn_front_frame_next(), (void *)t->mem, (unsigned long long)t->guest, pooled != NULL, same_mem, t->rt_tick, t->alias_tick, t->gpu_written, b->target, vt->levels, vt->layers, vt->rs);
        if (bdlog_on() && bd_tex(t) && !pooled) { g_bd_fresh = t; g_bd_fresh_frame = nvn_front_frame_next(); }
        if (td) { td->makes++; td->make_tk += tk() - tu0; }
        if (!same_mem && (can_color || vt->aspect != VK_IMAGE_ASPECT_COLOR_BIT)) {      /* an image nothing was written to reads as zero (the OpenGL driver's behaviour, which the comparison saw) */
            VkImageSubresourceRange sr = {vt->aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
            vt_layout(vt, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            if (vt->samples == 1) {
                CKPT_OP("clear of a new image (image, w, h, levels)", vt->img, vt->w, vt->h, vt->levels);
                if (can_color) { VkClearColorValue z; memset(&z, 0, sizeof z); vkCmdClearColorImage(R.cmd, vt->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &z, 1, &sr); }
                else { VkClearDepthStencilValue z = {0.0f, 0}; vkCmdClearDepthStencilImage(R.cmd, vt->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &z, 1, &sr); }
            }
        }
    }
    vt_check(vt);
    if (made) alias_inherit_vk(t);
    if (vt->decode == 3 && vt->is3d) vt->decode = 1;      /* astc_decode_vk.comp is 2D: a 3D ASTC texture keeps the software decoder */
    if (sync && !t->dead && nvn_front_tex_changed(t)) {      /* (finalized: its memory may hold something else now; the image keeps the texels) */
        if (!tu0) tu0 = tk();
        LONG64 read0 = td ? tk() : 0;
        g_put_vt = vt;
        cmd_begin();
        if (!nvn_front_tex_read(t, vt->decode == 1, vt_put)) { static int n; if (n++ < 20) printf("nvn_vk: texture %dx%d format 0x%x: its memory is not readable; not uploaded\n", t->b.width, t->b.height, t->b.format); }
        if (td) { td->reads++; td->read_tk += tk() - read0; td->bytes += R.upload_bytes - ub0; }
        bcd_flush();
        acd_flush();
        vt->bk_ok = 0;                             /* (decode 2) the guest memory's blocks again */
        R.uploads++;
    }
    if (tu0 && !g_ta_inside) {                     /* made or read again at its use (a draw, a copy, a target): the frame pays */
        LONG64 d = tk() - tu0;
        if (td) td->late_tk += d;
        g_up_fr_tk += d; g_up_fr_n++; g_up_fr_bytes += R.upload_bytes - ub0;
        g_late_n++; g_late_tk += d;
        if (g_in_fight) { g_late_fight_n++; g_late_fight_tk += d; }
    }
    return vt;
}
static VTex *vt_get(Tex *t) { return vt_get2(t, 1); }
/* A texture that is finalized without ever having been drawn (nvn_gl.c job_tex_retire): only what the CPU filled, never a
 * target (tex_ahead's rule). Off with the rest of SSBU_VK_DEADTEX=0. */
void nvn_vk_tex_before_retire(Tex *t) {
    static int on = -1;
    Fmt f;
    if (on < 0) { const char *e = getenv("SSBU_VK_DEADTEX"); on = !(e && !atoi(e)); }
    if (!on || !V.alive || t->gpu_written || (!t->mem && !t->b.packaged) || t->b.samples > 1 || t->b.width <= 0 || t->b.height <= 0 || !nvn_front_fmt(t->b.format, &f) || f.kind != 4) return;
    vt_get(t);
}
/* Textures of one shape over the same memory (nvn_gl.c rt_alias_note and the rules after it): on the console they are one
 * memory; here each texture object has an image of its own, so the one shown, sampled or copied from takes the texels of the
 * one drawn into last. Without this the game's whole picture stayed black on Vulkan. TOMO_VK_ALIAS=0: off (test). */
static int alias_on(void) { static int on = -1; if (on < 0) { const char *e = getenv("TOMO_VK_ALIAS"); on = !e || atoi(e); } return on; }
static LONG64 g_alias_copies;
static int alias_copy(Tex *from, Tex *to) {          /* every level and layer of from's image into to's (the same shape) */
    VTex *s = from->vk, *d = to->vk;
    VkImageCopy rg[16];
    int n = 0;
    if (!s || !d || s == d || s->w != d->w || s->h != d->h || s->d != d->d || s->fmt != d->fmt || s->samples != d->samples || s->aspect != d->aspect || s->is3d != d->is3d) return 0;
    for (int l = 0; l < s->levels && l < d->levels && n < 16; l++, n++) {
        memset(&rg[n], 0, sizeof rg[n]);
        rg[n].srcSubresource.aspectMask = rg[n].dstSubresource.aspectMask = s->aspect;
        rg[n].srcSubresource.mipLevel = rg[n].dstSubresource.mipLevel = (uint32_t)l;
        rg[n].srcSubresource.layerCount = rg[n].dstSubresource.layerCount = (uint32_t)(s->is3d ? 1 : s->layers < d->layers ? s->layers : d->layers);
        rg[n].extent.width = (uint32_t)lvl_(s->w, l); rg[n].extent.height = (uint32_t)lvl_(s->h, l); rg[n].extent.depth = (uint32_t)(s->is3d ? lvl_(s->d, l) : 1);
    }
    if (!n) return 0;
    pass_end(); cmd_begin();
    vt_layout(s, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); vt_layout(d, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    vkCmdCopyImage(R.cmd, s->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, d->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, (uint32_t)n, rg);
    d->shadow_ok = 0;                    /* the destination's texels just changed: its sampled-while-bound copy is stale (issue #41) */
    to->gpu_written = 1; to->rb_landed = 0; g_alias_copies++;
    if (bdlog_on() && (bd_tex(from) || bd_tex(to))) printf("bdlog: frame %lld alias_copy %llx(rt%lld) -> %llx %dx%d fmt0x%x\n", (long long)nvn_front_frame_next(), (unsigned long long)from->guest, from->rt_tick, (unsigned long long)to->guest, to->b.width, to->b.height, (int)to->b.format);
    return 1;
}
static void alias_refresh_vk(Tex *t, int done) {     /* before t is sampled, copied from or shown (done: the frame is drawn, a bound target counts) */
    Tex *a = t->alias_from;
    if (bdlog_on() && bd_tex(t)) printf("bdlog: frame %lld refresh mem %p from %llx a_rt %lld t_rt %lld at %lld a_vk %d t_vk %d dead %d done %d\n", (long long)nvn_front_frame_next(), (void *)t->mem, a ? (unsigned long long)a->guest : 0ull, a ? a->rt_tick : -1ll, t->rt_tick, t->alias_tick, a && a->vk ? 1 : 0, t->vk ? 1 : 0, a ? a->dead : -1, done);
    if (!a || !alias_on() || a->dead || a->rt_tick <= t->alias_tick || a->rt_tick <= t->rt_tick || !a->vk || !t->vk || a->vk == t->vk) return;
    if (!done) { if (R.depth.tex == a) return; for (int i = 0; i < R.ncol; i++) if (R.col[i].tex == a) return; }      /* still being drawn: later */
    if (alias_copy(a, t)) t->alias_tick = a->rt_tick;
}
static void alias_inherit_vk(Tex *t) {               /* a new image starts with the newest picture drawn over its memory */
    Tex *best = alias_on() && t->b.samples <= 1 ? nvn_front_alias_newest(t, 0, 1) : NULL;
    if (bdlog_on() && bd_tex(t)) printf("bdlog: frame %lld inherit mem %p best %llx rt %lld alias_on %d samples %d\n", (long long)nvn_front_frame_next(), (void *)t->mem, best ? (unsigned long long)best->guest : 0ull, best ? best->rt_tick : -1ll, alias_on(), t->b.samples);
    if (best && alias_copy(best, t)) t->alias_tick = best->rt_tick;
}
static void alias_pull_vk(Tex *t) {                  /* before t becomes a render target: a newer picture drawn over its memory comes into it */
    long long mine = t->rt_tick > t->alias_tick ? t->rt_tick : t->alias_tick;
    Tex *best = alias_on() && t->vk ? nvn_front_alias_newest(t, mine, 0) : NULL;
    if (best && alias_copy(best, t)) t->alias_tick = best->rt_tick;
}
static void alias_handoff_vk(Tex *t) {               /* before t's image goes: the textures taking their texels from it take them now */
    Tex *to[16];
    int n = alias_on() ? nvn_front_alias_takers(t, to, 16) : 0;
    for (int i = 0; i < n; i++) { alias_refresh_vk(to[i], 1); to[i]->alias_from = NULL; }
}
/* Session 8, render thread, after every present. A texture used to get its image, and its texels read out of the game's
 * memory (hash, de-swizzle, copy into the stream ring), at the first draw that sampled it: the first frame of a fight paid
 * 37-50 ms for the stage's and the fighters' textures (runs s7fn2 / s7gn2, frames 1804-1823). Here every block-compressed
 * texture the game has made (nvnTextureInitialize) and not yet drawn with is given its image two frames after the render
 * thread first saw it, under a time budget per frame (4 ms outside a fight, 1 ms in one; one texture is always taken, so a
 * very large one can exceed it): the loading screen absorbs the work. Only compressed formats: they cannot be render
 * targets, so nothing the GPU is about to write is touched; if the game fills the memory later, the draw sees the change
 * (nvn_front_tex_changed) and reads it again, as before. SSBU_VK_TEXAHEAD=0 = as before (everything at the first draw). */
static int fight_recent(void);                     /* nvn_vk_m4.c */
static void present_progress(float frac);          /* session 11: the held loading screen presented again with the progress bar (defined above vk_present) */
static LONG64 g_ovl_presents, g_ovl_frames;        /* extra presents of a held loading screen; normal frames drawn with the thin bar */
static int holdlog_on(void);
static void tex_ahead(LONG64 frame) {
    static int on = -1;
    static Tex *done_head;
    static LONG64 fq;
    if (on < 0) { const char *e = getenv("SSBU_VK_TEXAHEAD"); LARGE_INTEGER f; QueryPerformanceFrequency(&f); fq = f.QuadPart; on = !(e && !atoi(e)); }
    if (!on) return;
    Tex *head = nvn_front_tex_first();
    if (head == done_head) return;
    int fr = fight_recent();
    LONG64 t0 = tk(), budget = fq * (fr ? 1 : 4) / 1000;
    int pending = 0, taken = 0;
    Tex *oldest_pending = NULL;                    /* everything older than it is done: the next walk stops there */
    g_ta_inside = 1;
    for (Tex *t = head; t && t != done_head; t = t->all_next) {
        Fmt f;
        if (t->ahead_seen < 0) continue;
        if (t->vk || t->dead) { t->ahead_seen = -1; continue; }
        if (!t->ahead_seen) { t->ahead_seen = frame + 1; pending++; oldest_pending = t; continue; }
        if (frame + 1 - t->ahead_seen < 2) { pending++; oldest_pending = t; continue; }
        if (t->gpu_written || (!t->mem && !t->b.packaged) || t->b.samples > 1 || t->b.width <= 0 || t->b.height <= 0 || !nvn_front_fmt(t->b.format, &f) || f.kind != 4) { t->ahead_seen = -1; continue; }
        if (taken && tk() - t0 > budget) { pending++; oldest_pending = t; continue; }
        if (fr) {
            /* in and around a fight (a frame of the last 600 had fighters) only what is certainly cheap: at most 512 KB, no
             * decoding on the CPU, no wrap of the stream ring (a wrap waits for the GPU). Measured without this rule (runs s8b
             * frame 3549, s8d 4297, s8f 3840: the result screen's textures arriving while the fight ends, in frames without
             * a dispatch): 15-22 ms after one present and a frame of 34-35 ms. The others wait for a frame far from a fight,
             * or are made at their use as before. */
            /* (Left to their first draw, not pending: Tomodachi Life's island has dispatches in every frame, so "near a fight"
             * never ends, and a texture kept pending made every present walk all of them again: 7.5 % of the render thread
             * with 70 Miis, 2026-11-03.) */
            VTex probe;
            if (t->data_size > (512u << 10)) { t->ahead_seen = -1; continue; }
            if (R.ring_pos + 2 * (uint64_t)t->data_size + (1u << 20) > R.ring_size) { pending++; oldest_pending = t; continue; }
            tex_vkfmt(t->b.format, &probe.expand, &probe.decode);
            if (probe.decode == 1) { t->ahead_seen = -1; continue; }
        }
        LONG64 b0 = R.upload_bytes;
        vt_get(t);
        t->ahead_seen = -1; taken++;
        g_ta_n++; g_ta_bytes += R.upload_bytes - b0;
    }
    g_ta_inside = 0;
    LONG64 d = tk() - t0;
    g_ta_tk += d; if (d > g_ta_max_tk) g_ta_max_tk = d;
    if (d * 1000 > 6 * fq && holdlog_on()) { static int nl; if (nl++ < 100) printf("nvn_vk_tex: frame %lld (%s): %d textures made ahead after the present in %.1f ms\n", (long long)frame, fr ? "in or near a fight" : "far from a fight", taken, (double)d * 1000.0 / (double)fq); }
    done_head = !pending ? head : oldest_pending->all_next;      /* (NULL: walk to the end) */
}
/* tex_view_obj's rules: the effective view of `t` through `v`. */
static void eview_of(Tex *t, VTex *vt, const View *v, EView *e) {
    EView base;
    memset(&base, 0, sizeof base);
    base.target = t->b.target; base.format = t->b.format; base.nlvl = vt->levels; base.nlay = nvn_front_tex_layers(t); base.dsmode = t->b.dsmode;
    memcpy(base.swz, t->b.swz, 4);
    *e = base;
    if (!v || !(v->set & 0x80)) return;
    if (v->set & 1) { e->lvl0 = v->lvl0; e->nlvl = v->nlvl; }
    if (v->set & 2) { e->lay0 = v->lay0; e->nlay = v->nlay; }
    if ((v->set & 4) && v->format) e->format = v->format;
    if (v->set & 8) memcpy(e->swz, v->swz, 4);
    if (v->set & 16) e->dsmode = (v->set >> 6) & 1;   /* View: the mode is bit 6 of set (nvn_front.h) */
    if (v->set & 32) e->target = v->target;
    if (e->lvl0 < 0 || e->lvl0 >= base.nlvl) e->lvl0 = 0;
    if (e->nlvl <= 0 || e->lvl0 + e->nlvl > base.nlvl) e->nlvl = base.nlvl - e->lvl0;
    if (e->lay0 < 0 || e->lay0 >= base.nlay) e->lay0 = 0;
    if (e->nlay <= 0 || e->lay0 + e->nlay > base.nlay) e->nlay = base.nlay - e->lay0;
    if (t->b.target == 2 || t->b.samples > 1) { e->target = base.target; e->lay0 = 0; e->nlay = base.nlay; }
    if ((e->target == 1 || e->target == 7 || e->target == 0) && e->nlay > 1) e->nlay = 1;
    if (e->target == 8 && e->nlay != 6) e->target = e->nlay == 1 ? 1 : 4;
    if (e->target == 9 && e->nlay % 6) e->target = 4;
}
enum { DIM_1D, DIM_2D, DIM_3D, DIM_CUBE, DIM_1DA, DIM_2DA, DIM_CUBEA };
static const VkImageViewType k_vtype[7] = {VK_IMAGE_VIEW_TYPE_1D, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_VIEW_TYPE_3D, VK_IMAGE_VIEW_TYPE_CUBE, VK_IMAGE_VIEW_TYPE_1D_ARRAY, VK_IMAGE_VIEW_TYPE_2D_ARRAY, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY};
static int target_dim(int target) { static const int m[10] = {DIM_1D, DIM_2D, DIM_3D, DIM_1DA, DIM_2DA, DIM_2D, DIM_2DA, DIM_2D, DIM_CUBE, DIM_CUBEA}; return target >= 0 && target < 10 ? m[target] : DIM_2D; }
/* dim < 0: an attachment view (one level, one layer, both aspects, no swizzle). */
static VView *vt_view(VTex *vt, const EView *e, int dim, int attach) {
    for (VView **pn = &vt->views, *n; (n = *pn) != NULL; pn = &n->next)
        if (n->vtype == dim && n->attach == attach && !memcmp(&n->e, e, sizeof *e)) {
            if (pn != &vt->views) { *pn = n->next; n->next = vt->views; vt->views = n; }      /* the latest first: draws ask for the same few (10 % of the render thread on the 70-Mii island) */
            return n;
        }
    VView *n = calloc(1, sizeof *n);
    VkImageViewCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    static const VkComponentSwizzle sw[6] = {VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ONE, VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_G, VK_COMPONENT_SWIZZLE_B, VK_COMPONENT_SWIZZLE_A};
    int ex, dec;
    n->e = *e; n->vtype = dim; n->attach = attach;
    ci.image = vt->img; ci.format = vt->fmt;
    if (e->format != vt->t->b.format && vt->aspect == VK_IMAGE_ASPECT_COLOR_BIT && vt->decode != 1 && !vt->expand) { VkFormat f = tex_vkfmt(e->format, &ex, &dec); if (f && !ex && dec == vt->decode && fmt_aspect(f) == VK_IMAGE_ASPECT_COLOR_BIT) ci.format = f; }      /* decode 2: BC as BC (RGBA8 as RGBA8) */
    if (attach) {
        ci.viewType = VK_IMAGE_VIEW_TYPE_2D; ci.subresourceRange.aspectMask = vt->aspect;
        ci.subresourceRange.baseMipLevel = (uint32_t)e->lvl0; ci.subresourceRange.levelCount = 1; ci.subresourceRange.baseArrayLayer = (uint32_t)e->lay0; ci.subresourceRange.layerCount = 1;      /* 3D: the slice (2D-array compatible image) */
        if (e->nlay > 1) { ci.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY; ci.subresourceRange.layerCount = (uint32_t)e->nlay; }      /* layered rendering (2D arrays only): gl_Layer selects the slice */
    } else {
        int lay = e->nlay;
        if (dim == DIM_1D || dim == DIM_2D || dim == DIM_3D) lay = 1; else if (dim == DIM_CUBE) lay = 6; else if (dim == DIM_CUBEA) lay -= lay % 6;
        ci.viewType = k_vtype[dim];
        ci.subresourceRange.aspectMask = vt->aspect == VK_IMAGE_ASPECT_COLOR_BIT ? VK_IMAGE_ASPECT_COLOR_BIT : (vt->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) && (e->dsmode == 1 || vt->aspect == VK_IMAGE_ASPECT_STENCIL_BIT) ? VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
        ci.subresourceRange.baseMipLevel = (uint32_t)e->lvl0; ci.subresourceRange.levelCount = (uint32_t)e->nlvl; ci.subresourceRange.baseArrayLayer = (uint32_t)(vt->is3d ? 0 : e->lay0); ci.subresourceRange.layerCount = (uint32_t)(vt->is3d ? 1 : lay);
        ci.components.r = sw[e->swz[0] < 6 ? e->swz[0] : 0]; ci.components.g = sw[e->swz[1] < 6 ? e->swz[1] : 0]; ci.components.b = sw[e->swz[2] < 6 ? e->swz[2] : 0]; ci.components.a = sw[e->swz[3] < 6 ? e->swz[3] : 0];
    }
    VkResult r = vkCreateImageView(V.device, &ci, NULL, &n->view);
    if (r != VK_SUCCESS) vkd_fail("vkCreateImageView (type %d, format %d of image format %d, levels %d+%d, layers %d+%d of %d, attach %d): %s", (int)ci.viewType, (int)ci.format, (int)vt->fmt, e->lvl0, e->nlvl, e->lay0, e->nlay, vt->layers, attach, vk_result_name(r));
    n->id = ++g_view_id; if (!n->id) n->id = ++g_view_id;
    n->next = vt->views; vt->views = n; R.views++;
    return n;
}

/* ---------------------------------------------------------------- samplers (shared by value, never deleted before shutdown) */
static struct { SamplerParams p; VkSampler s; } g_smp[2048];
static int g_nsmp;
static uint16_t g_smp_hash[4096];                  /* 1 + the index of a sampler, by the hash of its parameters (0: none): no scan of all of them per draw */
static VkSampler g_smp_default;
static uint64_t fnv(uint64_t h, const void *p, size_t n);
static VkSampler sampler_get(const SamplerParams *p) {
    /* NVN wrap index -> GL (nvn_gl.c sampler_gl) -> Vulkan. GL: 0 GL_CLAMP, 1 REPEAT, 2 MIRROR_CLAMP_EXT (0x8742),
     * 3 MIRROR_CLAMP_TO_EDGE (0x8743), 4 MIRROR_CLAMP_TO_BORDER_EXT (0x8912), 5 CLAMP_TO_BORDER, 6 MIRRORED_REPEAT,
     * 7 CLAMP_TO_EDGE. Vulkan has no legacy GL_CLAMP, mirror-clamp-once or mirror-clamp-to-border; index 0 takes
     * CLAMP_TO_BORDER and index 4 keeps MIRROR_CLAMP_TO_EDGE, the nearest available modes.
     * (2026-12-16 audit: index 0 was CLAMP_TO_EDGE here, so out-of-range shadow taps read edge texels in Vulkan
     * where OpenGL reads the sampler border colour.) */
    static const VkSamplerAddressMode wrap[8] = {VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, VK_SAMPLER_ADDRESS_MODE_REPEAT, VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE,
                                                 VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE};
    typedef char smp_params_are_48_bytes[sizeof *p == 48 ? 1 : -1];
    uint64_t w[6], hw = 0x9E3779B97F4A7C15ull;      /* 8 bytes a step: fnv's byte steps were 5 % of the render thread at every sampler of every draw (in-memory table only) */
    memcpy(w, p, sizeof w);
    for (int i = 0; i < 6; i++) hw = (hw ^ w[i]) * 0xBF58476D1CE4E5B9ull;
    unsigned hk = (unsigned)(hw >> 52);
    if (g_smp_hash[hk] && !memcmp(&g_smp[g_smp_hash[hk] - 1].p, p, sizeof *p)) return g_smp[g_smp_hash[hk] - 1].s;
    for (int i = 0; i < g_nsmp; i++) if (!memcmp(&g_smp[i].p, p, sizeof *p)) { g_smp_hash[hk] = (uint16_t)(i + 1); return g_smp[i].s; }
    VkSamplerCreateInfo ci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    VkSamplerCustomBorderColorCreateInfoEXT cb = {VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT};
    VkSamplerReductionModeCreateInfo red = {VK_STRUCTURE_TYPE_SAMPLER_REDUCTION_MODE_CREATE_INFO};
    int minf = p->min < 6 ? p->min : 1;          /* nearest, linear, nearest-mip-nearest, linear-mip-nearest, nearest-mip-linear, linear-mip-linear */
    ci.minFilter = (minf & 1) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST; ci.magFilter = p->mag ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    ci.mipmapMode = minf >= 4 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    ci.addressModeU = wrap[p->ws & 7]; ci.addressModeV = wrap[p->wt & 7]; ci.addressModeW = wrap[p->wr & 7];
    ci.mipLodBias = p->bias; ci.minLod = p->lodmin < 0 ? 0 : p->lodmin; ci.maxLod = p->lodmax;
    if (minf < 2) { ci.minLod = 0; ci.maxLod = 0.25f; }      /* no mip maps: level 0 only (the Vulkan specification's own mapping of GL_NEAREST / GL_LINEAR) */
    if (ci.maxLod < ci.minLod) ci.maxLod = ci.minLod;
    float aniso = p->aniso;
    {   /* track O: anisotropic_filtering in graphics.ini = at least that on samplers that filter linearly between mip levels (not shadow-compare samplers) */
        static LONG64 raised;
        float want = (float)gfx_options()->aniso;
        if (want > aniso && minf >= 4 && p->cmode != 1) { aniso = want; raised++; if (raised == 1 || raised % 100 == 0) printf("nvn_vk: anisotropic_filtering=%d: %lld samplers raised so far (this one from %.0f)\n", gfx_options()->aniso, (long long)raised, p->aniso); }
    }
    if (aniso > 1.0f && D.f2.features.samplerAnisotropy) { ci.anisotropyEnable = VK_TRUE; ci.maxAnisotropy = aniso > V.props.limits.maxSamplerAnisotropy ? V.props.limits.maxSamplerAnisotropy : aniso; }
    if (p->cmode == 1) { ci.compareEnable = VK_TRUE; ci.compareOp = (VkCompareOp)(p->cfunc ? (p->cfunc - 1) & 7 : 7); }
    {   /* the OpenGL path can only use four border colours (bindless handles: sampler_gl); the same rounding here */
        float b[4] = {p->border[0], p->border[1], p->border[2], p->border[3]}, mx = b[0] > b[1] ? b[0] : b[1];
        int rgb, al;
        if (b[2] > mx) mx = b[2];
        rgb = mx >= 0.5f; al = b[3] >= 0.5f;
        if (p->border_kind) { int32_t bi[4]; memcpy(bi, p->border, 16); rgb = bi[0] || bi[1] || bi[2]; al = bi[3] != 0; }
        if (!rgb) ci.borderColor = p->border_kind ? (al ? VK_BORDER_COLOR_INT_OPAQUE_BLACK : VK_BORDER_COLOR_INT_TRANSPARENT_BLACK) : (al ? VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK);
        else if (al) ci.borderColor = p->border_kind ? VK_BORDER_COLOR_INT_OPAQUE_WHITE : VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        else {
            int uses = (p->ws & 7) == 5 || (p->wt & 7) == 5 || (p->wr & 7) == 5;
            if (uses && !D.has_cbc) nvn_vk_missing("a sampler border colour (1, 1, 1, 0) on a GPU without VK_EXT_custom_border_color");
            if (D.has_cbc) {
                ci.borderColor = p->border_kind ? VK_BORDER_COLOR_INT_CUSTOM_EXT : VK_BORDER_COLOR_FLOAT_CUSTOM_EXT;
                if (p->border_kind) { cb.customBorderColor.int32[0] = cb.customBorderColor.int32[1] = cb.customBorderColor.int32[2] = 1; }
                else { cb.customBorderColor.float32[0] = cb.customBorderColor.float32[1] = cb.customBorderColor.float32[2] = 1.0f; }
                cb.pNext = ci.pNext; ci.pNext = &cb;
            }
        }
    }
    if (p->reduction == 1 || p->reduction == 2) {
        if (!D.f12.samplerFilterMinmax) nvn_vk_missing("a min / max reduction sampler on a GPU without samplerFilterMinmax");
        else { red.reductionMode = p->reduction == 1 ? VK_SAMPLER_REDUCTION_MODE_MIN : VK_SAMPLER_REDUCTION_MODE_MAX; red.pNext = ci.pNext; ci.pNext = &red; }
    }
    if (p->lod_snap != 0.0f) nvn_vk_missing("a sampler with LOD snap");
    VkSampler s;
    VKC(vkCreateSampler(V.device, &ci, NULL, &s));
    if (g_nsmp == 2048) vkd_fail("more than 2048 distinct samplers");
    g_smp[g_nsmp].p = *p; g_smp[g_nsmp++].s = s;
    g_smp_hash[hk] = (uint16_t)g_nsmp;
    return s;
}

/* MAC2 / V_novids (2026-10-21). A GPU without VK_EXT_vertex_input_dynamic_state (MoltenVK; an RX 550 / Polaris on AMD's
 * Windows driver): the vertex layout of a draw (per location: format, binding, offset; per binding: instance rate,
 * divisor) is part of the pipeline, the strides stay dynamic (VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE, Vulkan 1.3).
 * Where the layout lives in the key:
 *   - macOS: inside it (PKEY_VI = NvkVl vi: the MAC2 fields under one name, the same bytes), in pipes.bin as before;
 *   - elsewhere: the three pad bytes of the key hold the NUMBER of the layout (nvk_vl_id: 24 bits of a hash of the
 *     layout, the next free number on a collision), the layouts are in ../cache/vk/vi_layouts.bin, the keys in
 *     pipes_novi.bin. On a GPU that has the extension the pad bytes stay zero: PKey, pipes.bin and the prepared markers
 *     are those of before, to the byte. nvn_vk_m4.c only names PKEY_VI / NVK_VI_PIPE / VK_PIPES_BIN / nvk_vl_rec_ok on
 *     lines it already had (its WD_SLEEP uses __LINE__). */
typedef struct { uint32_t na, nb, rate; uint32_t loc[16], fmt[16], bind[16], off[16], div[17]; } NvkVl;
#ifdef __APPLE__
#define PKEY_VI NvkVl vi;
#else
#define PKEY_VI
#endif
typedef struct {
    VkVertexInputBindingDescription b[17];
    VkVertexInputAttributeDescription a[16];
    VkVertexInputBindingDivisorDescriptionEXT dd[17];
    VkPipelineVertexInputDivisorStateCreateInfoEXT di;
    VkPipelineVertexInputStateCreateInfo vi;
} NvkVi;
static void nvk_vi_pipe(const void *key, VkDynamicState *dyn, VkGraphicsPipelineCreateInfo *gi, NvkVi *s);
static int nvk_vl_rec_ok(const void *key);         /* a key of the pipeline list whose layout is known (else it is not prewarmed) */
#define NVK_VI_PIPE(k, dyn, gi) NvkVi nvk_vi_; nvk_vi_pipe(k, dyn, gi, &nvk_vi_);
#include "nvn_vk_m4.c"                             /* session 4: stages, pipelines, workers (M4) */
#ifndef __APPLE__
/* The layout table: 8192 slots, open addressing by number. Filled only by the render thread (vi_key) and at start
 * (nvk_vl_load); the workers read it (nvk_vi_pipe): a layout is written before its number, and a number reaches a worker
 * only inside a key queued under g_sh_lock. */
#define NVK_VL_SLOTS 8192
#define NVK_VL_MAGIC 0x31594C56u                   /* "VLY1" */
typedef struct { volatile LONG id; NvkVl l; } NvkVlEnt;
typedef struct { uint32_t magic, id; NvkVl l; } NvkVlRec;
static NvkVlEnt *g_vlt;
static int g_nvl, g_vl_coll;
static uint32_t nvk_vl_get(const void *key) { const PKey *k = key; return (uint32_t)k->pad[0] | (uint32_t)k->pad[1] << 8 | (uint32_t)k->pad[2] << 16; }
static void nvk_vl_set(PKey *k, uint32_t id) { k->pad[0] = (uint8_t)id; k->pad[1] = (uint8_t)(id >> 8); k->pad[2] = (uint8_t)(id >> 16); }
static NvkVlEnt *nvk_vl_slot(uint32_t id) {        /* the slot of number id, or the empty slot where it would go */
    for (uint32_t i = id & (NVK_VL_SLOTS - 1), n = 0; n < NVK_VL_SLOTS; n++, i = (i + 1) & (NVK_VL_SLOTS - 1))
        if ((uint32_t)g_vlt[i].id == id || !g_vlt[i].id) return &g_vlt[i];
    return NULL;
}
static const NvkVl *nvk_vl_find(uint32_t id) { NvkVlEnt *e = id && g_vlt ? nvk_vl_slot(id) : NULL; return e && (uint32_t)e->id == id ? &e->l : NULL; }
static void nvk_vl_put(NvkVlEnt *e, uint32_t id, const NvkVl *l) { e->l = *l; InterlockedExchange(&e->id, (LONG)id); g_nvl++; }      /* a full barrier: the layout is visible before its number */
static void nvk_vl_load(void) {                    /* start, before the prewarm reads pipes_novi.bin */
    g_vlt = calloc(NVK_VL_SLOTS, sizeof *g_vlt);
    if (!g_vlt) vkd_fail("no memory for the vertex layout table");
    FILE *fp = fopen(vkc_file(VK_VL_FILE), "rb");
    NvkVlRec r;
    int bad = 0;
    if (fp) {
        while (fread(&r, sizeof r, 1, fp) == 1) {
            NvkVlEnt *e;
            if (r.magic != NVK_VL_MAGIC || !r.id || r.id > 0xffffffu || g_nvl > NVK_VL_SLOTS * 3 / 4 || !(e = nvk_vl_slot(r.id))) { bad = 1; break; }
            if (!e->id) nvk_vl_put(e, r.id, &r.l);
        }
        fclose(fp);
    }
    printf("nvn_vk: vertex layouts of earlier runs (../cache/vk/" VK_VL_FILE "): %d%s\n", g_nvl, bad ? " (the file ends in a bad record: read up to it)" : "");
}
static uint32_t nvk_vl_id(const NvkVl *l) {        /* render thread: the number of this layout; a new one is written to the file */
    uint32_t id = (uint32_t)fnv(0xcbf29ce484222325ULL, l, sizeof *l) & 0xffffffu;
    if (!id) id = 1;
    for (int n = 0; n < NVK_VL_SLOTS; n++, id = id >= 0xffffffu ? 1 : id + 1) {
        NvkVlEnt *e = nvk_vl_slot(id);
        if (!e) break;
        if (e->id) { if (!memcmp(&e->l, l, sizeof *l)) return id; g_vl_coll++; continue; }      /* the number of another layout: the next one */
        if (g_nvl > NVK_VL_SLOTS * 3 / 4) break;
        nvk_vl_put(e, id, l);
        NvkVlRec r; memset(&r, 0, sizeof r); r.magic = NVK_VL_MAGIC; r.id = id; r.l = *l;
        FILE *fp = fopen(vkc_file(VK_VL_FILE), "ab");
        if (fp) { fwrite(&r, 1, sizeof r, fp); fclose(fp); }
        return id;
    }
    nvn_vk_missing("more than 6144 distinct vertex layouts without VK_EXT_vertex_input_dynamic_state");
    return 0;
}
static int nvk_vl_rec_ok(const void *key) { uint32_t id = nvk_vl_get(key); return D.has_vids || !id || nvk_vl_find(id) != NULL; }
#else
static int nvk_vl_rec_ok(const void *key) { (void)key; return 1; }
#endif
/* pipe_make without dynamic vertex input: the key's layout becomes the pipeline's; the strides come with the buffers */
static void nvk_vi_pipe(const void *key, VkDynamicState *dyn, VkGraphicsPipelineCreateInfo *gi, NvkVi *s) {
    static const NvkVl empty;
    uint32_t nvdd = 0;
    if (D.has_vids) return;
#ifdef __APPLE__
    const NvkVl *l = &((const PKey *)key)->vi;
#else
    const NvkVl *l = nvk_vl_find(nvk_vl_get(key));
    if (!l) l = &empty;                            /* number 0: a pipeline without vertex input (the stencil clear) */
#endif
    memset(s, 0, sizeof *s);
    s->di.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_EXT;
    s->vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    dyn[19] = VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE;         /* in place of VK_DYNAMIC_STATE_VERTEX_INPUT_EXT */
    for (uint32_t b = 0; b < l->nb && b < 17; b++) {
        int inst = l->rate >> b & 1;
        s->b[b].binding = b; s->b[b].stride = 0; s->b[b].inputRate = inst ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX;
        if (inst && l->div[b] > 1) {
            if (D.has_vad && D.vad.vertexAttributeInstanceRateDivisor) { s->dd[nvdd].binding = b; s->dd[nvdd].divisor = l->div[b]; nvdd++; }
            else nvn_vk_missing("an instance divisor above 1 without VK_EXT_vertex_attribute_divisor");
        }
    }
    for (uint32_t a = 0; a < l->na && a < 16; a++) { s->a[a].location = l->loc[a]; s->a[a].binding = l->bind[a]; s->a[a].format = (VkFormat)l->fmt[a]; s->a[a].offset = l->off[a]; }
    s->vi.vertexBindingDescriptionCount = l->nb < 17 ? l->nb : 17; s->vi.pVertexBindingDescriptions = s->b;
    s->vi.vertexAttributeDescriptionCount = l->na < 16 ? l->na : 16; s->vi.pVertexAttributeDescriptions = s->a;
    if (nvdd) { s->di.vertexBindingDivisorCount = nvdd; s->di.pVertexBindingDivisors = s->dd; s->vi.pNext = &s->di; }
    gi->pVertexInputState = &s->vi;
}
#if 0   /* SUPERSEDED by nvn_vk_m4.c (session 3's stages and pipelines made at the draw); kept only until someone deletes the block */
/* ---------------------------------------------------------------- stages: machine code -> Vulkan GLSL -> SPIR-V -> module */
typedef struct { uint8_t unit, dim, shadow; uint16_t binding; } VSmp;
typedef struct VStage {
    uint64_t h; int stage, code_len, ok; uint32_t key[4], fo, in_attr, out_attr, id, cbufs, ssbos, ssbo_w, images, dep, tex_units; int uses_alpha, nsmp;
    VkPipeline cp; VkPipelineLayout cl; VkDescriptorSetLayout cdl[2];      /* compute stage: its pipeline */
    uint32_t local[3];
    VSmp smp[64];
    VkShaderModule mod; struct VStage *next;
} VStage;
/* M4 (design section 5): what a stage needs to become a module again without the translator and glslang, in
 * ..\cache\vk\stage\<stage>_<hash of machine code, constants, variant, translator version>.st */
#define MX_VK_VERSION 4u                           /* part of the stage hash: change it when mx_translate's Vulkan text changes */
typedef struct { uint32_t magic; int32_t stage, code_len; uint32_t key[4], fo; uint64_t spv; uint32_t cbufs, ssbos, ssbo_w, images, dep, tex_units, in_attr, out_attr; int32_t uses_alpha, nsmp; VSmp smp[64]; } StageRec;
static CRITICAL_SECTION g_sh_lock;                 /* the stage and pipeline tables while the start-up workers run */
static VkPipelineCache g_pcache;
static LONG64 g_pw_stages, g_pw_pipes, g_pw_failed, g_pipe_miss;
static VStage *g_vstage[4096];
static uint32_t g_vstage_ids;
static int (*g_glsl_to_spirv)(int, const char *, uint32_t **, size_t *, char *, size_t);
static void (*g_spirv_free)(uint32_t *);
static uint64_t fnv(uint64_t h, const void *p, size_t n) { const uint8_t *b = p; for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x100000001B3ULL; return h; }
static uint64_t g_spv_unused;
static VkShaderModule module_from_spv(uint64_t h) {              /* any thread; NULL when the file is not there */
    char path[128];
    VkShaderModule mod = NULL;
    snprintf(path, sizeof path, "../cache/vk/spv/%016llx.spv", (unsigned long long)h);
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END); long n = ftell(fp); fseek(fp, 0, SEEK_SET);
    uint32_t *words = n > 20 && n % 4 == 0 ? malloc((size_t)n) : NULL;
    if (words && fread(words, 1, (size_t)n, fp) == (size_t)n && words[0] == 0x07230203) {
        VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = (size_t)n; ci.pCode = words;
        if (vkCreateShaderModule(V.device, &ci, NULL, &mod) != VK_SUCCESS) mod = NULL;
    }
    free(words); fclose(fp);
    return mod;
}
static void stage_rec_path(char *path, size_t n, int s, uint64_t h) { snprintf(path, n, "../cache/vk/stage/%d_%016llx.st", s, (unsigned long long)h); }
/* A stage from its record on disk (the caller holds g_sh_lock when workers run). NULL when there is none. */
static VStage *vstage_from_rec(int s, uint64_t h) {
    char path[128];
    StageRec r;
    stage_rec_path(path, sizeof path, s, h);
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    size_t got = fread(&r, 1, sizeof r, fp);
    fclose(fp);
    if (got != sizeof r || r.magic != 0x52545356 + MX_VK_VERSION || r.stage != s || r.nsmp < 0 || r.nsmp > 64) return NULL;
    VkShaderModule mod = module_from_spv(r.spv);
    if (!mod) return NULL;
    VStage *v = calloc(1, sizeof *v);
    v->h = h; v->stage = s; v->code_len = r.code_len; memcpy(v->key, r.key, 16); v->fo = r.fo; v->id = ++g_vstage_ids;
    v->cbufs = r.cbufs; v->ssbos = r.ssbos; v->ssbo_w = r.ssbo_w; v->images = r.images; v->dep = r.dep; v->tex_units = r.tex_units; v->in_attr = r.in_attr; v->out_attr = r.out_attr;
    v->uses_alpha = r.uses_alpha; v->nsmp = r.nsmp; memcpy(v->smp, r.smp, sizeof v->smp);
    v->mod = mod; v->ok = 1;
    v->next = g_vstage[h & 4095]; g_vstage[h & 4095] = v;
    InterlockedIncrement64(&R.modules);
    return v;
}
static VkShaderModule module_from_glsl(int stage, const char *glsl, const char *what, uint64_t *spv_hash) {
    char path[128], log[2000];
    uint32_t *words = NULL;
    size_t count = 0;
    int from_dll = 0;
    VkShaderModule mod = NULL;
    LONG64 t_mod = tk();
    uint64_t h = fnv(0xcbf29ce484222325ULL ^ (uint64_t)stage ^ 0x5601, glsl, strlen(glsl));
    *spv_hash = h;
    snprintf(path, sizeof path, "../cache/vk/spv/%016llx.spv", (unsigned long long)h);
    FILE *fp = fopen(path, "rb");
    if (fp) {
        fseek(fp, 0, SEEK_END); long n = ftell(fp); fseek(fp, 0, SEEK_SET);
        if (n > 20 && n % 4 == 0) { words = malloc((size_t)n); count = (size_t)n / 4; if (fread(words, 1, (size_t)n, fp) != (size_t)n || words[0] != 0x07230203) { free(words); words = NULL; } }
        fclose(fp);
    }
    if (!words) {
        if (!g_glsl_to_spirv) {
            HMODULE m = LoadLibraryA("ssbu_glslang.dll");
            g_glsl_to_spirv = m ? (void *)GetProcAddress(m, "ssbu_glsl_to_spirv") : NULL; g_spirv_free = m ? (void *)GetProcAddress(m, "ssbu_spirv_free") : NULL;
            if (!g_glsl_to_spirv || !g_spirv_free) vkd_fail("ssbu_glslang.dll cannot be loaded (build_glslang.bat makes it)");
        }
        if (!g_glsl_to_spirv(stage, glsl, &words, &count, log, sizeof log)) {
            snprintf(path, sizeof path, "../cache/vk/rejected_%016llx.glsl", (unsigned long long)h);      /* the text, for the report */
            CreateDirectoryA("../cache/vk", NULL);
            if ((fp = fopen(path, "w"))) { fputs(glsl, fp); fclose(fp); }
            printf("nvn_vk: %s: glslang rejected the translated text (%s): %s\n", what, path, log); fflush(stdout); return NULL;
        }
        from_dll = 1;
        CreateDirectoryA("../cache/vk", NULL); CreateDirectoryA("../cache/vk/spv", NULL);
        fp = fopen(path, "wb");
        if (fp) { fwrite(words, 4, count, fp); fclose(fp); }
    }
    VkShaderModuleCreateInfo ci = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = count * 4; ci.pCode = words;
    VKC(vkCreateShaderModule(V.device, &ci, NULL, &mod));
    if (from_dll) g_spirv_free(words); else free(words);
    InterlockedIncrement64(&R.modules);
    g_tm[6] += tk() - t_mod;
    return mod;
}
static VStage *vstage_get(Prog *p, int s, const uint32_t *key, uint32_t fo) {
    Stage *st = &p->st[s];
    VStage *v = st->vk;
    if (!st->code) return NULL;
    uint32_t dep_a = v && s == 0 ? v->dep | v->dep << 16 : 0;      /* 2026-10-20: bit 16 + n of key[0]: attribute n decoded from A2B10G10R10 SNORM (key_fits of nvn_vk_m4.c) */
    if (v && ((key[0] ^ v->key[0]) & dep_a) == 0 && ((key[1] ^ v->key[1]) & dep_a) == 0 && ((key[2] ^ v->key[2]) & v->tex_units) == 0 && ((key[3] ^ v->key[3]) & v->tex_units) == 0 && v->fo == fo) return v->ok ? v : NULL;
    const uint8_t *cdata = st->cdata_copy && st->ctl[3] ? st->cdata_copy : NULL;       /* the front end's copy: a compute stage's code can start past its data section (layout 0x12345679) */
    uint64_t h = fnv(0xcbf29ce484222325ULL ^ (uint64_t)s, st->code, (size_t)st->code_len);
    if (s == 5) { h = fnv(h, st->local, sizeof st->local); h = fnv(h, &st->smem_bytes, 4); h = fnv(h, &st->lmem_bytes, 4); }
    if (cdata) h = fnv(h ^ st->ctl[3], cdata, st->ctl[3]);
    h = fnv(h, key, 16); h = fnv(h, &fo, 4);
    { uint32_t ver = MX_VK_VERSION; h = fnv(h, &ver, 4); }
    if (s == 0 && !(nvn_front_clip_modes() >> 8 & 0xff)) h = fnv(h, "dm1", 3);      /* the game's depth mode -1..1 (MxIn.depth_m1) */
    if (wide_on() && s == 0) h = fnv(h, "wv0", 3);   /* widescreen: as ssrc_hb (nvn_vk_m4.c) */
    if (wide_on() && s == 1) h = fnv(h, "wv1", 3);
    if (s == 1 && RS_ON) h = fnv(h, "rs1", 3);
    for (v = g_vstage[h & 4095]; v; v = v->next) if (v->h == h && v->stage == s && v->code_len == st->code_len && v->fo == fo && !memcmp(v->key, key, 16)) { st->vk = v; memcpy(v->local, st->local, sizeof v->local); return v->ok ? v : NULL; }
    {   LONG64 t_mod = tk();
        v = vstage_from_rec(s, h);                 /* met in an earlier run: no translator, no glslang */
        g_tm[6] += tk() - t_mod;
        if (v) { st->vk = v; memcpy(v->local, st->local, sizeof v->local); return v; }
    }
    MxIn in;
    MxOut out;
    char what[64];
    memset(&in, 0, sizeof in); memset(&out, 0, sizeof out);
    in.stage = s; in.code = st->code; in.code_len = st->code_len; in.cdata = cdata; in.cdata_size = cdata ? st->ctl[3] : 0;
    in.int_attrs = key[0]; in.sint_attrs = key[1]; in.int_tex = key[2]; in.sint_tex = key[3]; in.force_out = fo;
    in.depth_m1 = s == 0 && !(nvn_front_clip_modes() >> 8 & 0xff);
    if (s == 1 && RSX_ON) in.screen_scale = 1;       /* as vstage_build (nvn_vk_m4.c) */
    if ((s == 0 || s == 1) && wide_on()) in.wide = 1 + nvn_wide_camera_on();
    in.target = 1; in.binding_base = 40u * (unsigned)s; in.ssbo_base = 40u * (unsigned)s + 20; in.tex_base = 40u * (unsigned)s; in.image_base = 40u * (unsigned)s + 32; in.wmask_binding = 40u * (unsigned)s + 38;
    if (s == 5) {                                  /* compute has a layout of its own (design, section 4): the bindings of stage 0 */
        in.binding_base = 0; in.ssbo_base = 20; in.tex_base = 0; in.image_base = 32; in.wmask_binding = 38; in.track_writes = 1;
        memcpy(in.local_size, st->local, sizeof in.local_size); in.smem_bytes = st->smem_bytes; in.lmem_bytes = st->lmem_bytes;
    }
    v = calloc(1, sizeof *v);
    v->h = h; v->stage = s; v->code_len = st->code_len; memcpy(v->key, key, 16); v->fo = fo; v->id = ++g_vstage_ids;
    v->next = g_vstage[h & 4095]; g_vstage[h & 4095] = v;
    st->vk = v;
    snprintf(what, sizeof what, "program #%d %s stage", p->serial, s == 5 ? "compute" : s ? "fragment" : "vertex");
    if (!mx_translate(&in, &out)) { printf("nvn_vk: %s: machine code not translated: %s\n", what, out.why); fflush(stdout); return NULL; }
    {   /* TEST: TOMO_VK_GLSL=<folder>: every translated stage's text as <stage>_<hash>.glsl */
        static int gd_set; static const char *gd;
        if (!gd_set) { gd = getenv("TOMO_VK_GLSL"); gd_set = 1; }
        if (gd && out.glsl) { char pth[300]; snprintf(pth, sizeof pth, "%s/%d_id%d.glsl", gd, s, v->id); FILE *gf = fopen(pth, "w"); if (gf) { fputs(out.glsl, gf); fclose(gf); } }
    }
    uint64_t spv_hash = 0;
    v->mod = module_from_glsl(s, out.glsl, what, &spv_hash);
    memcpy(v->local, st->local, sizeof v->local);
    v->cbufs = out.cbufs; v->ssbos = out.ssbos; v->ssbo_w = out.ssbo_written; v->images = out.images; v->in_attr = out.in_attr; v->out_attr = out.out_attr; v->dep = s == 0 ? out.int_dep : 0; v->tex_units = out.tex_units; v->uses_alpha = out.uses_alpha; v->nsmp = out.nsmp;
    if (s == 0) v->dep = out.int_dep; else v->tex_units = out.tex_units | out.int_dep;
    v->tex_units = out.tex_units;
    for (int i = 0; i < out.nsmp && i < 64; i++) {
        const char *ty = out.smp[i].type;
        int arr = strstr(ty, "Array") != NULL, dim = strstr(ty, "Cube") ? (arr ? DIM_CUBEA : DIM_CUBE) : strstr(ty, "3D") ? DIM_3D : strstr(ty, "1D") ? (arr ? DIM_1DA : DIM_1D) : (arr ? DIM_2DA : DIM_2D);
        if (strstr(ty, "MS") || strstr(ty, "Rect") || strstr(ty, "Buffer")) { static char msg[96]; snprintf(msg, sizeof msg, "a shader sampler of type %s", ty); nvn_vk_missing(msg); }
        v->smp[i].unit = out.smp[i].unit; v->smp[i].dim = (uint8_t)dim; v->smp[i].shadow = out.smp[i].shadow; v->smp[i].binding = out.smp[i].binding;
    }
    free(out.glsl);
    v->ok = v->mod != NULL;
    if (v->ok) {
        char path[128];
        StageRec r;
        memset(&r, 0, sizeof r);
        r.magic = 0x52545356 + MX_VK_VERSION; r.stage = s; r.code_len = v->code_len; memcpy(r.key, v->key, 16); r.fo = v->fo; r.spv = spv_hash;
        r.cbufs = v->cbufs; r.ssbos = v->ssbos; r.ssbo_w = v->ssbo_w; r.images = v->images; r.dep = v->dep; r.tex_units = v->tex_units; r.in_attr = v->in_attr; r.out_attr = v->out_attr;
        r.uses_alpha = v->uses_alpha; r.nsmp = v->nsmp; memcpy(r.smp, v->smp, sizeof r.smp);
        CreateDirectoryA("../cache/vk", NULL); CreateDirectoryA("../cache/vk/stage", NULL);
        stage_rec_path(path, sizeof path, s, v->h);
        FILE *fp = fopen(path, "wb");
        if (fp) { fwrite(&r, 1, sizeof r, fp); fclose(fp); }
    }
    return v->ok ? v : NULL;
}

/* ---------------------------------------------------------------- pipelines (made at the draw that first needs them: session 2; workers are M4) */
typedef struct { uint32_t vs, fs, chanmask, sample_mask; int32_t cfmt[8], dfmt; uint8_t topo_class, ncolor, samples, poly, a2c, dclamp, logic, sshade, blend_on, pad[3]; uint8_t blend[8][8]; } PKey;
typedef struct Pipe { PKey k; VkPipeline p; VkPipelineLayout layout; VkDescriptorSetLayout dl[2]; int nb[2], push0; VStage *vs, *fs; struct Pipe *next; } Pipe;
static Pipe *g_pipes[1024];
static void pkey_targets(PKey *k);
static int pkey_targets_of(PKey *k, int ncol, const TargetRef *col, const TargetRef *depth);
static VkBlendFactor blend_factor(unsigned f) {
    static const uint8_t m[9] = {VK_BLEND_FACTOR_SRC_COLOR, VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR, VK_BLEND_FACTOR_SRC_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_FACTOR_DST_ALPHA, VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA,
                                 VK_BLEND_FACTOR_DST_COLOR, VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR, VK_BLEND_FACTOR_SRC_ALPHA_SATURATE};
    if (f >= 3 && f <= 0xB) return (VkBlendFactor)m[f - 3];
    switch (f) { case 1: return VK_BLEND_FACTOR_ZERO; case 2: return VK_BLEND_FACTOR_ONE; case 0x10: return VK_BLEND_FACTOR_SRC1_COLOR; case 0x11: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR; case 0x12: return VK_BLEND_FACTOR_SRC1_ALPHA;
                 case 0x13: return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA; case 0x61: return VK_BLEND_FACTOR_CONSTANT_COLOR; case 0x62: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR; case 0x63: return VK_BLEND_FACTOR_CONSTANT_ALPHA;
                 case 0x64: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA; }
    return VK_BLEND_FACTOR_ONE;
}
static VkBlendOp blend_op(unsigned e) { static const uint8_t m[6] = {VK_BLEND_OP_ADD, VK_BLEND_OP_ADD, VK_BLEND_OP_SUBTRACT, VK_BLEND_OP_REVERSE_SUBTRACT, VK_BLEND_OP_MIN, VK_BLEND_OP_MAX}; return (VkBlendOp)m[e < 6 ? e : 1]; }
static void layout_bindings(VStage *v, int s, VkDescriptorSetLayoutBinding *b0, int *n0, VkDescriptorSetLayoutBinding *b1, int *n1) {
    VkFlags sf = s ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT;
    for (unsigned n = 1; n < 18; n++) if (v->cbufs >> n & 1) { VkDescriptorSetLayoutBinding b = {40u * (unsigned)s + n, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, sf, NULL}; b0[(*n0)++] = b; }
    for (unsigned k = 0; k < 16; k++) if (v->ssbos >> k & 1) { VkDescriptorSetLayoutBinding b = {40u * (unsigned)s + 20 + k, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, sf, NULL}; b0[(*n0)++] = b; }
    for (int i = 0; i < v->nsmp; i++) { VkDescriptorSetLayoutBinding b = {v->smp[i].binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, sf, NULL}; b1[(*n1)++] = b; }
}
/* Makes the pipeline of a key (any thread: the device calls are thread-safe, the pipeline cache is synchronised by the driver). */
static Pipe *pipe_make(const PKey *k, VStage *vs, VStage *fs, double *took) {
    Pipe *p = calloc(1, sizeof *p);
    LARGE_INTEGER t0, t1, fq;
    QueryPerformanceCounter(&t0);
    p->k = *k; p->vs = vs; p->fs = fs;
    VkDescriptorSetLayoutBinding b0[80], b1[140];
    layout_bindings(vs, 0, b0, &p->nb[0], b1, &p->nb[1]);
    if (fs) layout_bindings(fs, 1, b0, &p->nb[0], b1, &p->nb[1]);
    for (int i = 0; i < 2; i++) {
        VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        li.bindingCount = (uint32_t)p->nb[i]; li.pBindings = i ? b1 : b0;
        if (i == 0 && D.has_push && p->nb[0] <= 32) { li.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR; p->push0 = 1; }      /* 32: the smallest maxPushDescriptors a device may have */
        VKC(vkCreateDescriptorSetLayout(V.device, &li, NULL, &p->dl[i]));
    }
    VkPushConstantRange pc = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, 24};      /* always 24 (the vec2 mx_fcs at 16): a layout made before a live widescreen toggle must take the wider push; unread words are ignored */
    VkPipelineLayoutCreateInfo pl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 2; pl.pSetLayouts = p->dl; pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &pc;
    VKC(vkCreatePipelineLayout(V.device, &pl, NULL, &p->layout));

    VkPipelineShaderStageCreateInfo st[2];
    memset(st, 0, sizeof st);
    st[0].sType = st[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT; st[0].module = vs->mod; st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; st[1].module = fs ? fs->mod : NULL; st[1].pName = "main";
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = k->topo_class == 0 ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST : k->topo_class == 1 ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1; vp.scissorCount = 1;
    VkPipelineRasterizationProvokingVertexStateCreateInfoEXT pv = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_PROVOKING_VERTEX_STATE_CREATE_INFO_EXT};
    pv.provokingVertexMode = VK_PROVOKING_VERTEX_MODE_LAST_VERTEX_EXT;
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = k->poly == 0 ? VK_POLYGON_MODE_POINT : k->poly == 1 ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL; rs.depthClampEnable = k->dclamp; rs.lineWidth = 1.0f;
    if (D.has_pv) rs.pNext = &pv;
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    VkSampleMask smask = k->sample_mask;
    ms.rasterizationSamples = (VkSampleCountFlagBits)(k->samples ? k->samples : 1); ms.alphaToCoverageEnable = k->a2c; ms.pSampleMask = &smask;
    if (k->sshade == 1 && D.f2.features.sampleRateShading) { ms.sampleShadingEnable = VK_TRUE; ms.minSampleShading = 1.0f; }
    VkPipelineDepthStencilStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.maxDepthBounds = 1.0f;
    VkPipelineColorBlendAttachmentState ba[8];
    memset(ba, 0, sizeof ba);
    for (int i = 0; i < k->ncolor; i++) {
        const uint8_t *b = k->blend[i];
        ba[i].blendEnable = k->blend_on >> i & 1; ba[i].colorWriteMask = (k->chanmask >> (i * 4)) & 15;
        ba[i].srcColorBlendFactor = blend_factor(b[0]); ba[i].dstColorBlendFactor = blend_factor(b[1]); ba[i].srcAlphaBlendFactor = blend_factor(b[2]); ba[i].dstAlphaBlendFactor = blend_factor(b[3]);
        ba[i].colorBlendOp = blend_op(b[4]); ba[i].alphaBlendOp = blend_op(b[5]);
    }
    VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = k->ncolor; cb.pAttachments = ba;
    if (k->logic != 3 && D.f2.features.logicOp) { cb.logicOpEnable = VK_TRUE; cb.logicOp = (VkLogicOp)(k->logic & 15); }
    static const VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_LINE_WIDTH, VK_DYNAMIC_STATE_DEPTH_BIAS, VK_DYNAMIC_STATE_BLEND_CONSTANTS, VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,
        VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE, VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE, VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,
        VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE, VK_DYNAMIC_STATE_DEPTH_COMPARE_OP, VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE, VK_DYNAMIC_STATE_STENCIL_OP, VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE, VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE,
        VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE, VK_DYNAMIC_STATE_VERTEX_INPUT_EXT};
    VkPipelineDynamicStateCreateInfo dy = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dy.dynamicStateCount = sizeof dyn / sizeof *dyn; dy.pDynamicStates = dyn;
    VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    VkFormat cf[8];
    for (int i = 0; i < 8; i++) cf[i] = (VkFormat)k->cfmt[i];
    ri.colorAttachmentCount = k->ncolor; ri.pColorAttachmentFormats = cf;
    if (fmt_aspect((VkFormat)k->dfmt) & VK_IMAGE_ASPECT_DEPTH_BIT) ri.depthAttachmentFormat = (VkFormat)k->dfmt;
    if (k->dfmt && (fmt_aspect((VkFormat)k->dfmt) & VK_IMAGE_ASPECT_STENCIL_BIT)) ri.stencilAttachmentFormat = (VkFormat)k->dfmt;
    VkGraphicsPipelineCreateInfo gi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gi.pNext = &ri; gi.stageCount = fs ? 2 : 1; gi.pStages = st; gi.pInputAssemblyState = &ia; gi.pViewportState = &vp; gi.pRasterizationState = &rs; gi.pMultisampleState = &ms;
    gi.pDepthStencilState = &ds; gi.pColorBlendState = &cb; gi.pDynamicState = &dy; gi.layout = p->layout;
    VkResult r = vkCreateGraphicsPipelines(V.device, g_pcache, 1, &gi, NULL, &p->p);
    if (r != VK_SUCCESS) vkd_fail("vkCreateGraphicsPipelines (vertex stage %u, fragment stage %u, %d colour targets, depth format %d): %s", k->vs, k->fs, k->ncolor, k->dfmt, vk_result_name(r));
    QueryPerformanceCounter(&t1); QueryPerformanceFrequency(&fq);
    *took = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)fq.QuadPart;
    InterlockedIncrement64(&R.pipelines);
    return p;
}
/* ..\cache\vk\pipes.bin: every pipeline key this PC ever needed, with its stages named by their hashes (design section 5:
 * "pipes.txt"). Read at start by the workers; a key missing at a draw is made there and appended (once per key per PC). */
typedef struct { uint32_t magic, compute; uint64_t vs_h, fs_h; PKey k; } PipeRec;
#define PIPEREC_MAGIC (0x31455049u + MX_VK_VERSION)
static void piperec_append(const PKey *k, VStage *vs, VStage *fs, int compute) {
    PipeRec r;
    memset(&r, 0, sizeof r);
    r.magic = PIPEREC_MAGIC; r.compute = (uint32_t)compute; r.vs_h = vs->h; r.fs_h = fs ? fs->h : 0;
    if (k) { r.k = *k; r.k.vs = r.k.fs = 0; }
    CreateDirectoryA("../cache/vk", NULL);
    FILE *fp = fopen("../cache/vk/pipes.bin", "ab");
    if (fp) { fwrite(&r, 1, sizeof r, fp); fclose(fp); }
}
static Pipe *pipe_get(const PKey *k, VStage *vs, VStage *fs) {
    uint64_t h = fnv(0xcbf29ce484222325ULL, k, sizeof *k);
    for (Pipe *p = g_pipes[h & 1023]; p; p = p->next) if (!memcmp(&p->k, k, sizeof *k)) return p;
    double ms = 0;
    LONG64 t0 = tk();
    Pipe *p = pipe_make(k, vs, fs, &ms);           /* never met on this PC: made here, the frame is late once (counted) */
    g_tm[5] += tk() - t0;
    g_pipe_miss++;
    if (D.debug) printf("nvn_vk: pipeline miss %lld: stages %u/%u, class %d, %d colour (format %d), depth %d, samples %d: %.1f ms\n", (long long)g_pipe_miss, k->vs, k->fs, k->topo_class, k->ncolor, k->cfmt[0], k->dfmt, k->samples, ms);
    p->next = g_pipes[h & 1023]; g_pipes[h & 1023] = p;
    piperec_append(k, vs, fs, 0);
    return p;
}

#endif
/* ---------------------------------------------------------------- passes */
static int target_level(const TargetRef *r) { return (r->view.set & 0x81) == 0x81 ? r->view.lvl0 : 0; }
/* The layer count this target wants as an attachment: >1 only for a layered draw (a 2D-array texture bound over
 * several layers, the guest writing gl_Layer per slice), else 1 (the slice at lay0). A 3D target is always slices:
 * NVN binds it per slice (target_view takes the raw guest lay0), and a multi-slice 3D write binds the texture once
 * per slice in one MRT pass (the wish-menu LUT build: eight attachments lay0..7, its shader never touches gl_Layer).
 * Mirrors the OpenGL conditions (layered_rt / tex_view_obj in nvn_gl.c): a format-changing view, samples, a scaled
 * or compressed image keep slices; SSBU_VK_LAYERED=0 restores the slice behaviour everywhere (A/B switch). */
static int vk_layered_on(void) { static int on = -1; if (on < 0) { const char *e = getenv("SSBU_VK_LAYERED"); on = !e || atoi(e); } return on; }   /* 0: slice attachments everywhere (A/B switch) */
static int target_layers_of(const TargetRef *r, VTex *vt) {
    Tex *t = r->tex;
    int lay0, nlay, tot;
    if (!vk_layered_on() || !t || t->dead || !vt || vt->rs || vt->decode || vt->samples > 1) return 1;
    if ((r->view.set & 0x84) == 0x84 && r->view.format && r->view.format != t->b.format) return 1;
    if (vt->is3d) return 1;      /* per-slice binding (see above): never a whole-depth layered attachment */
    {
        EView e;
        eview_of(t, vt, &r->view, &e);
        if (e.target != 4 && e.target != 6) return 1;      /* 2D arrays only (cubes keep their per-face slices for now) */
        lay0 = e.lay0; nlay = e.nlay; tot = vt->layers;
        if (lay0 < 0 || lay0 >= tot) lay0 = 0;
        if (nlay <= 0 || lay0 + nlay > tot) nlay = tot - lay0;
    }
    return nlay > 1 ? nlay : 1;
}
/* target_layers_of without vt_get: pass_begin decides R.pass_layers BEFORE the attachment loop calls vt_get on every
 * target, and vt_get may create/upload/submit mid-record (it changed the boot/island timing enough to lose the
 * thumbnail chain on every run, kill-switch included, because the call happened before the env check). Everything
 * target_layers_of reads off the VTex is derivable from the builder here, so the pre-pass creates nothing; the real
 * vt_get in the loop below still does. A texture that already has an image just uses it. */
static int target_layers_of_pure(const TargetRef *r) {
    Tex *t = r->tex;
    Fmt f;
    int ex = 0, dec = 0, lay0, nlay, tot, is3d;
    VkFormat vkfmt;
    VkFlags aspect;
    if (!vk_layered_on() || !t || t->dead) return 1;
    if (t->vk) return target_layers_of(r, (VTex *)t->vk);
    if (t->b.samples > 1 || dec) return 1;
    if ((r->view.set & 0x84) == 0x84 && r->view.format && r->view.format != t->b.format) return 1;
    vkfmt = tex_vkfmt(t->b.format, &ex, &dec);
    if (!vkfmt || dec || !nvn_front_fmt(t->b.format, &f)) return 1;      /* vt_get would fall back to RGBA8: stay slices */
    aspect = fmt_aspect(vkfmt);
    is3d = t->b.target == 2;
    if (RSX_ON && !dec && rs_screen_class(t->b.width > 0 ? t->b.width : 1, t->b.height > 0 ? t->b.height : 1) &&
        (((t->b.target == 1 || t->b.target == 5) && nvn_front_tex_layers(t) == 1) || t->b.target == 4) &&
        !(rs_ui_native() && wintex_is(t)) &&
        (aspect != VK_IMAGE_ASPECT_COLOR_BIT || (f.kind != 4 && fmt_supported(vkfmt, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)))) return 1;   /* vt_get would scale it (vt->rs) */
    if (is3d) return 1;      /* per-slice binding (see target_layers_of): never a whole-depth layered attachment */
    {
        VTex probe;
        EView e;
        memset(&probe, 0, sizeof probe);
        probe.levels = nvn_front_tex_levels(t);   /* eview_of reads only this from the VTex */
        eview_of(t, &probe, &r->view, &e);
        if (e.target != 4 && e.target != 6) return 1;
        lay0 = e.lay0; nlay = e.nlay; tot = nvn_front_tex_layers(t);
        if (lay0 < 0 || lay0 >= tot) lay0 = 0;
        if (nlay <= 0 || lay0 + nlay > tot) nlay = tot - lay0;
    }
    return nlay > 1 ? nlay : 1;
}
static VkImageView target_view(const TargetRef *r, VTex *vt) {
    EView e;
    eview_of(r->tex, vt, &r->view, &e);
    memset(e.swz, 0, 4); e.nlvl = 1; e.format = r->tex->b.format; e.target = 1; e.dsmode = 0;
    { int nl = R.pass_layers > 1 ? target_layers_of(r, vt) : 1; e.nlay = nl == R.pass_layers ? nl : 1; }      /* layered pass: the array view; anything inconsistent falls back to the slice */
    if (e.nlay == 1 && vt->is3d && (r->view.set & 0x82) == 0x82) {      /* eview_of forces lay0=0 for 3D (the sampled view); an attachment slice uses the raw guest layer, as GL's layered_rt does: the LUT build binds the 8x8x8 texture 8 times in one MRT pass (lay0..7) and all slices aliased slice 0 */
        int tot = lvl_(vt->d, e.lvl0), lay0 = r->view.lay0;
        e.lay0 = lay0 >= 0 && lay0 < tot ? lay0 : 0;
    }
    if ((r->view.set & 0x84) == 0x84 && r->view.format) e.format = r->view.format;
    return vt_view(vt, &e, -1, 1)->view;
}
/* A block-compressed texture drawn through an uncompressed view of the block's size (BC3 as RGBA32UI: the game compresses
 * its Mii faces on the GPU, one fragment = one 4x4 block). Vulkan has no such attachment: the image cannot be a colour
 * attachment and the view's format is outside its class (validation 06087, 01761, 01208); with a full island of 70 Miis the
 * NVIDIA driver crashed in vkCmdBeginRendering or the device was lost (a write to an invalid address). As on OpenGL
 * (nvn_gl.c bc_target), the pass draws into an uncompressed scratch image of the block grid's size, and when the pass ends
 * its texels go into the texture's level: scratch -> buffer -> level, which suits every level (one smaller than a block
 * too). Scratches are kept by format and size: the title compresses 4 faces x 9 levels every third frame. */
static struct { VkFormat fmt; int w, h; VTex *sh; } g_bcpool[64];
static int g_bcpool_n;
static struct { VTex *vt, *sh; int level, layer, bpb; } g_bcpend[8];
static int g_bcpend_n;
static VkBuffer g_bcbuf;
static VMem g_bcbuf_mem;
#define BCBUF_SIZE ((uint64_t)16 << 20)
static LONG64 g_bc_rt_copies;
static VTex *bc_rt(const TargetRef *r, VTex *vt) {      /* the scratch to draw into instead of vt, or NULL */
    Fmt tf, vf;
    Tex *t = r->tex;
    int ex = 0, dec = 0;
    if ((r->view.set & 0x84) != 0x84 || !r->view.format || vt->decode == 1 || !nvn_front_fmt(t->b.format, &tf) || tf.kind != 4) return NULL;
    if (!nvn_front_fmt(r->view.format, &vf) || vf.kind != 0 || vf.bpb != tf.bpb || g_bcpend_n == 8) return NULL;
    VkFormat f = tex_vkfmt(r->view.format, &ex, &dec);
    if (!f || ex || dec) return NULL;
    int level = target_level(r), layer = (r->view.set & 0x82) == 0x82 ? r->view.lay0 : 0;
    int w = (lvl_(vt->w, level) + tf.bw - 1) / tf.bw, h = (lvl_(vt->h, level) + tf.bh - 1) / tf.bh;
    VTex *sh = NULL;
    for (int i = 0; i < g_bcpool_n && !sh; i++) {
        int busy = 0;
        for (int k = 0; k < g_bcpend_n; k++) busy |= g_bcpend[k].sh == g_bcpool[i].sh;
        if (g_bcpool[i].fmt == f && g_bcpool[i].w == w && g_bcpool[i].h == h && !busy) sh = g_bcpool[i].sh;
    }
    if (!sh) {
        if (g_bcpool_n == 64) { nvn_vk_missing("more than 64 sizes of compressed render targets"); return NULL; }      /* shortcut: no recycling; the faces of a frame need few */
        VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        VkMemoryRequirements rq;
        sh = calloc(1, sizeof *sh);
        sh->magic = 0x56544558; sh->fmt = f; sh->aspect = VK_IMAGE_ASPECT_COLOR_BIT; sh->w = w; sh->h = h; sh->d = sh->levels = sh->layers = sh->samples = 1;
        ci.imageType = VK_IMAGE_TYPE_2D; ci.format = f; ci.extent.width = (uint32_t)w; ci.extent.height = (uint32_t)h; ci.extent.depth = 1;
        ci.mipLevels = ci.arrayLayers = 1; ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT; ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkResult rr = vkCreateImage(V.device, &ci, NULL, &sh->img);
        if (rr != VK_SUCCESS) vkd_fail("vkCreateImage (compressed render target scratch %dx%d format %d): %s", w, h, (int)f, vk_result_name(rr));
        vkGetImageMemoryRequirements(V.device, sh->img, &rq);
        sh->mem = vmem_alloc(rq, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
        VKC(vkBindImageMemory(V.device, sh->img, sh->mem.mem, sh->mem.off));
        vi.image = sh->img; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = f;
        vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; vi.subresourceRange.levelCount = vi.subresourceRange.layerCount = 1;
        sh->views = calloc(1, sizeof *sh->views);
        VKC(vkCreateImageView(V.device, &vi, NULL, &sh->views->view));
        sh->layout = VK_IMAGE_LAYOUT_UNDEFINED;
        g_bcpool[g_bcpool_n].fmt = f; g_bcpool[g_bcpool_n].w = w; g_bcpool[g_bcpool_n].h = h; g_bcpool[g_bcpool_n++].sh = sh;
        R.images++; R.images_live++;
        static int nlog;
        if (nlog++ < 5) printf("nvn_vk: compressed render target: texture format 0x%x %dx%d level %d drawn through a %dx%d scratch of format 0x%x\n", t->b.format, t->b.width, t->b.height, level, w, h, r->view.format);
    }
    g_bcpend[g_bcpend_n].vt = vt; g_bcpend[g_bcpend_n].sh = sh; g_bcpend[g_bcpend_n].level = level; g_bcpend[g_bcpend_n].layer = layer; g_bcpend[g_bcpend_n++].bpb = tf.bpb;
    return sh;
}
static void bc_rt_flush(void) {      /* (the pass has ended) the scratches' texels into their textures' levels */
    for (int i = 0; i < g_bcpend_n; i++) {
        VTex *vt = g_bcpend[i].vt, *sh = g_bcpend[i].sh;
        int level = g_bcpend[i].level, layer = g_bcpend[i].layer;
        if (vt->magic != 0x56544558 || (uint64_t)sh->w * (uint64_t)sh->h * (uint64_t)g_bcpend[i].bpb > BCBUF_SIZE) continue;
        vt->shadow_ok = 0;               /* the scratch's texels land in vt below: any sampled-while-bound copy of it is stale (issue #41) */
        if (!g_bcbuf) g_bcbuf = vbuf_new(BCBUF_SIZE, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &g_bcbuf_mem);
        vt_layout(sh, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        vt_layout(vt, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;      /* (the last copy out of the buffer first) */
        vkCmdPipelineBarrier(R.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        VkBufferImageCopy c;
        memset(&c, 0, sizeof c);
        c.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; c.imageSubresource.layerCount = 1;
        c.imageExtent.width = (uint32_t)sh->w; c.imageExtent.height = (uint32_t)sh->h; c.imageExtent.depth = 1;
        vkCmdCopyImageToBuffer(R.cmd, sh->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_bcbuf, 1, &c);
        g_bc_rt_copies++;
        if (vt->decode == 2) {                     /* an RGBA8 image (no BC textures on the GPU): the blocks decoded into it (bcd_flush's barriers) */
            if (vt->is3d) continue;
            if (layer == 0) bk_put(vt, level, g_bcbuf, 0);
            bcd_add(g_bcbuf, g_bcbuf_mem.map, 0, bcd_codec(vt->t->b.format), vt, level, layer, lvl_(vt->w, level), lvl_(vt->h, level));
            bcd_flush();
            continue;
        }
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(R.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        c.imageSubresource.mipLevel = (uint32_t)level;      /* tightly packed: a row of the level's blocks = a row of the scratch */
        c.imageSubresource.baseArrayLayer = (uint32_t)(vt->is3d ? 0 : layer); c.imageOffset.z = vt->is3d ? layer : 0;
        c.imageExtent.width = (uint32_t)lvl_(vt->w, level); c.imageExtent.height = (uint32_t)lvl_(vt->h, level);
        vkCmdCopyBufferToImage(R.cmd, g_bcbuf, vt->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    }
    g_bcpend_n = 0;
}
/* Duplicate colour targets (the same subresource bound twice, issue #34): the later slot draws into a scratch
 * attachment instead. The scratch matches the first slot's format, size, layers and samples, so the pipeline built
 * for the guest's target list still validates; its texels are thrown away. One scratch per size, and never two in
 * one pass (the generation marks the ones this pass has taken). */
static struct { VkFormat fmt; int w, h, layers, samples; unsigned gen; VTex *vt; } *g_discard;   /* grows: a fixed pool that runs out silently rebinds the duplicate (issues #29/#34) */
static int g_discard_n, g_discard_cap;
static unsigned g_discard_gen;
static VTex *discard_image(VkFormat fmt, int w, int h, int layers, int samples) {
    for (int i = 0; i < g_discard_n; i++) if (g_discard[i].fmt == fmt && g_discard[i].w == w && g_discard[i].h == h && g_discard[i].layers == layers && g_discard[i].samples == samples && g_discard[i].gen != g_discard_gen) {
        g_discard[i].gen = g_discard_gen;
        return g_discard[i].vt;
    }
    if (g_discard_n == g_discard_cap) {
        int nc = g_discard_cap ? g_discard_cap * 2 : 64;
        void *p = realloc(g_discard, (size_t)nc * sizeof *g_discard);
        if (!p) { static int nfail; if (nfail++ < 5) printf("nvn_vk: duplicate-target discard pool: cannot grow to %d scratches; the repeat binds as before\n", nc); return NULL; }
        g_discard = p; g_discard_cap = nc;
    }
    VTex *vt = calloc(1, sizeof *vt);
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    VkMemoryRequirements rq;
    vt->magic = 0x56544558; vt->fmt = fmt; vt->aspect = VK_IMAGE_ASPECT_COLOR_BIT; vt->w = w; vt->h = h; vt->d = vt->levels = 1; vt->layers = layers; vt->samples = samples;
    ci.imageType = VK_IMAGE_TYPE_2D; ci.format = fmt; ci.extent.width = (uint32_t)w; ci.extent.height = (uint32_t)h; ci.extent.depth = 1;
    ci.mipLevels = 1; ci.arrayLayers = (uint32_t)layers; ci.samples = (VkSampleCountFlagBits)samples; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT; ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkResult rr = vkCreateImage(V.device, &ci, NULL, &vt->img);
    if (rr != VK_SUCCESS) vkd_fail("vkCreateImage (duplicate-target discard %dx%d format %d): %s", w, h, (int)fmt, vk_result_name(rr));
    vkGetImageMemoryRequirements(V.device, vt->img, &rq);
    vt->mem = vmem_alloc(rq, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
    VKC(vkBindImageMemory(V.device, vt->img, vt->mem.mem, vt->mem.off));
    vi.image = vt->img; vi.viewType = layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D; vi.format = fmt;
    vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; vi.subresourceRange.levelCount = 1; vi.subresourceRange.layerCount = (uint32_t)layers;
    vt->views = calloc(1, sizeof *vt->views);
    VKC(vkCreateImageView(V.device, &vi, NULL, &vt->views->view));
    vt->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    g_discard[g_discard_n].fmt = fmt; g_discard[g_discard_n].w = w; g_discard[g_discard_n].h = h; g_discard[g_discard_n].layers = layers;
    g_discard[g_discard_n].samples = samples; g_discard[g_discard_n].gen = g_discard_gen; g_discard[g_discard_n].vt = vt; g_discard_n++;
    R.images++; R.images_live++;
    return vt;
}
static void fl_pass(int w, int h, int fmt, int win, int ncol, int depth);      /* nvn_vk_flash.c (session 13) */
static int g_vk_test;                              /* session 13, TEST ONLY: SSBU_VK_TEST (see the dynamic state) */
static int pass_begin(void) {
    VkRenderingAttachmentInfo ca[8], da;
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    int w = 0, h = 0;
    struct { Tex *t; int level, lay, w, h, layers, samples; VkFormat fmt; } bound[8];   /* subresources attached so far (duplicate test in the loop) */
    int nbound = 0;
    if (R.in_pass) return 1;
    g_discard_gen++;
    LONG64 pb0 = g_dprof > 0 ? tk() : 0;   /* DRAWPROF sub-split of this pass begin (see PB_ADD) */
    if (g_split < 0) { const char *e = getenv("SSBU_VK_SPLIT"); g_split = e ? atoi(e) : V.props.vendorID == 0x10DE ? VK_SPLIT_NV : VK_SPLIT_DEFAULT; }
    if (g_split > 0 && R.recording && g_cmd_draws >= g_split) { cmd_submit(NULL, NULL); g_splits++; }      /* round 16: the GPU starts on what is recorded so far (a pass has just ended: nothing is cut in two) */
    /* issue #45: drivers that charge a pool for every descriptor of a layout (Mesa: 61 KB per texture set of the stage libraries' layout) filled 16 pools in one frame. A slot keeps its pools, so this bounds what they hold */
    if (R.recording && R.slot[R.cur].ipool >= 16) { cmd_submit(NULL, NULL); g_pool_splits++; }
    cmd_begin();
    R.pass_rs = 0;
    R.pass_layers = 1;
    {   /* a layered pass (gl_Layer over several slices of a 3D/2D-array target): every attachment bound below must
         * agree on the same layer count, or the pass keeps the slice attachments (and layerCount 1). Pure (no vt_get):
         * the attachment loop below makes/uploads the images as it always did. */
        int want = 0, single = 0, bad = 0;
        for (int i = 0; i < R.ncol; i++) {
            Tex *t = R.col[i].tex;
            int li;
            if (!t || t->dead) continue;
            li = target_layers_of_pure(&R.col[i]);
            if (li > 1) { if (!want) want = li; else if (li != want) bad = 1; } else single = 1;
        }
        if (R.depth.tex && !R.depth.tex->dead) {
            int ex2 = 0, dec2 = 0;
            VkFormat dfmt = tex_vkfmt(R.depth.tex->b.format, &ex2, &dec2);
            if (!dfmt || fmt_aspect(dfmt) != VK_IMAGE_ASPECT_COLOR_BIT) {   /* a colour format bound as depth is reported (and not made an attachment) below, as before */
                int li = target_layers_of_pure(&R.depth);
                if (li > 1) { if (!want) want = li; else if (li != want) bad = 1; } else single = 1;
            }
        }
        if (want > 1 && !single && !bad) {
            R.pass_layers = want;
            if (bdlog_on()) { static int nl; Tex *c0 = R.ncol ? R.col[0].tex : NULL; if (nl++ < 20) { View *tv = R.ncol ? &R.col[0].view : NULL; printf("bdlog: layered pass: %d layers, first target %p %dx%dx%d format 0x%x tg%d vset%x lvl%d+%d lay%d+%d, %d colour, depth %d\n", want, c0 ? (void *)c0->mem : NULL, c0 ? c0->b.width : 0, c0 ? c0->b.height : 0, c0 ? c0->b.depth : 0, c0 ? (int)c0->b.format : 0, c0 ? (int)c0->b.target : 0, tv ? (int)tv->set : 0, tv ? (int)tv->lvl0 : 0, tv ? (int)tv->nlvl : 0, tv ? (int)tv->lay0 : 0, tv ? (int)tv->nlay : 0, R.ncol, R.depth.tex && !R.depth.tex->dead); fflush(stdout); } }
        }
    }
    PB_ADD(DPP_PB_PRE);
    memset(ca, 0, sizeof ca); memset(&da, 0, sizeof da);
    for (int i = 0; i < R.ncol; i++) {
        Tex *t = R.col[i].tex;
        ca[i].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO; ca[i].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; ca[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        if (!t || t->dead) continue;
        VTex *vt = vt_get(t);
        PB_ADD(DPP_PB_VTGET);
        if (vt->aspect != VK_IMAGE_ASPECT_COLOR_BIT) { nvn_vk_missing("a depth format bound as colour target"); continue; }
        alias_pull_vk(t); nvn_front_rt_note(t); rt_note_cpu_read_vk(t, target_level(&R.col[i])); if (t->cpu_read) el_target(t);
        PB_ADD(DPP_PB_ALIAS);
        t->gpu_written = 1;
        if (bdlog_on() && bd_tex(t)) { static LONG64 bf = -1; static Tex *bt; LONG64 bf_now = nvn_front_frame_next(); if (bf_now != bf || bt != t) { bf = bf_now; bt = t; printf("bdlog: frame %lld pass target%d mem %p guest %llx level %d rt %lld\n", (long long)bf_now, i, (void *)t->mem, (unsigned long long)t->guest, target_level(&R.col[i]), t->rt_tick); if (t == g_bd_fresh && bf_now > 2500 && bf_now - g_bd_fresh_frame < 30) { g_bd_dump = t; if (!g_flk_log) { CreateDirectoryA("flicker", NULL); printf("bdlog: frame %lld fresh-capture draw log on%c", (long long)bf_now, 10); fflush(stdout); g_flk_log = 3; } } } }
        if (bdlog_on() && t->b.format == 0x25 && t->b.width == 240 && t->b.height == 135 && nvn_front_frame_next() > 2500) { static int thumb_done; if (!thumb_done) { thumb_done = 1; g_thumb_tex = t; CreateDirectoryA("flicker", NULL); printf("bdlog: frame %lld thumbnail writer pass mem %p guest %llx: draw log on%c", (long long)nvn_front_frame_next(), (void *)t->mem, (unsigned long long)t->guest, 10); fflush(stdout); if (!g_flk_log) g_flk_log = 2; } }
        {   /* the same subresource already attached in this pass (issue #34, as on OpenGL): this slot's output is
             * discarded into a scratch matching the first slot's attachment; the pipeline still sees the guest's
             * target list. Keyed on (texture, level, layer), layer -1 = unspecified/whole (overlaps any slice). */
            int level = target_level(&R.col[i]);
            int lay = (R.col[i].view.set & 0x82) == 0x82 ? R.col[i].view.lay0 : -1;
            int dup = -1;
            for (int j = 0; j < nbound; j++) if (bound[j].t == t && bound[j].level == level && (bound[j].lay == lay || bound[j].lay < 0 || lay < 0)) { dup = j; break; }
            if (dup >= 0) {
                VTex *dvt = discard_image(bound[dup].fmt, bound[dup].w, bound[dup].h, bound[dup].layers, bound[dup].samples);
                if (dvt) {
                    vt_layout(dvt, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                    ca[i].imageView = dvt->views->view; ca[i].imageLayout = dvt->layout;
                    if (!w) { w = bound[dup].w; h = bound[dup].h; }
                    { static int dlog; if (dlog++ < 20) printf("nvn_vk: colour target %d repeats %d (%dx%d format 0x%x level %d layer %d): its output is discarded\n", i, dup, t->b.width, t->b.height, (int)t->b.format, level, lay); }
                    PB_ADD(DPP_PB_VIEW);
                    {   /* GL records the slot in seen even though its output is discarded: a later slot of the
                         * same subresource is a duplicate too, and the depth target check sees it */
                        bound[nbound].t = t; bound[nbound].level = level; bound[nbound].lay = lay;
                        bound[nbound].w = bound[dup].w; bound[nbound].h = bound[dup].h;
                        bound[nbound].layers = bound[dup].layers; bound[nbound].samples = bound[dup].samples; bound[nbound].fmt = bound[dup].fmt; nbound++; }
                    continue;
                }   /* no scratch available: bind the repeat as before (logged in discard_image; issues #29/#34) */
            }
        }
        VTex *bc = bc_rt(&R.col[i], vt);
        if (bc) {                                  /* a compressed texture: its scratch is the attachment */
            vt_layout_rw(bc, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            ca[i].imageView = bc->views->view; ca[i].imageLayout = bc->layout;
            if (!w) { w = bc->w; h = bc->h; }
            bound[nbound].t = t; bound[nbound].level = target_level(&R.col[i]); bound[nbound].lay = (R.col[i].view.set & 0x82) == 0x82 ? R.col[i].view.lay0 : -1;
            bound[nbound].w = bc->w; bound[nbound].h = bc->h; bound[nbound].layers = R.pass_layers > 1 ? R.pass_layers : 1; bound[nbound].samples = vt->samples; bound[nbound].fmt = bc->fmt; nbound++;
            PB_ADD(DPP_PB_VIEW);
            continue;
        }
        vt_layout_rw(vt, vt->feedback ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        ca[i].imageView = target_view(&R.col[i], vt); ca[i].imageLayout = vt->layout;
        if (!w) { w = lvl_(vt->w, target_level(&R.col[i])); h = lvl_(vt->h, target_level(&R.col[i])); if (vt->rs) { R.pass_rs = 1; R.pass_sx = vt->sx; R.pass_sy = vt->sy; } }
        {   /* remember this subresource (and the attachment drawn into it) for the duplicate test above */
            VkFormat afmt = vt->fmt;
            if ((R.col[i].view.set & 0x84) == 0x84 && R.col[i].view.format) { int ex2 = 0, dec2 = 0; VkFormat f2 = tex_vkfmt(R.col[i].view.format, &ex2, &dec2); if (f2 && !ex2 && !dec2) afmt = f2; }
            bound[nbound].t = t; bound[nbound].level = target_level(&R.col[i]); bound[nbound].lay = (R.col[i].view.set & 0x82) == 0x82 ? R.col[i].view.lay0 : -1;
            bound[nbound].w = lvl_(vt->w, target_level(&R.col[i])); bound[nbound].h = lvl_(vt->h, target_level(&R.col[i]));
            bound[nbound].layers = R.pass_layers > 1 ? R.pass_layers : 1; bound[nbound].samples = vt->samples; bound[nbound].fmt = afmt; nbound++;
        }
        PB_ADD(DPP_PB_VIEW);
    }
    if (R.depth.tex && !R.depth.tex->dead) {
        VTex *vt = vt_get(R.depth.tex);
        PB_ADD(DPP_PB_VTGET);
        alias_pull_vk(R.depth.tex); nvn_front_rt_note(R.depth.tex);
        PB_ADD(DPP_PB_ALIAS);
        R.depth.tex->gpu_written = 1;
        int dupj = -1;   /* the index in bound[] of the colour slot repeating the depth subresource, if any */
        {   /* the depth target repeating a colour subresource (the same test as the colour duplicate test above, and
             * likewise before target_view): one storage at two attachment points is an incomplete framebuffer;
             * the colour slot keeps the storage, the depth attaches nothing */
            Tex *dt = R.depth.tex;
            int dlevel = target_level(&R.depth);
            int dlay = (R.depth.view.set & 0x82) == 0x82 ? R.depth.view.lay0 : -1;
            for (int j = 0; j < nbound; j++) if (bound[j].t == dt && bound[j].level == dlevel && (bound[j].lay == dlay || bound[j].lay < 0 || dlay < 0)) { dupj = j; break; }
            if (dupj >= 0) { static int dglog; if (dglog++ < 20) printf("nvn_vk: depth target repeats colour %d (%dx%d format 0x%x level %d layer %d): the depth attaches nothing\n", dupj, dt->b.width, dt->b.height, (int)dt->b.format, dlevel, dlay); }
        }
        if (vt->aspect == VK_IMAGE_ASPECT_COLOR_BIT) nvn_vk_missing("a colour format bound as depth target");
        else if (RS_ON && rs_ui_native() && vt->rs && !R.pass_rs && w && (lvl_(vt->w, target_level(&R.depth)) != w || lvl_(vt->h, target_level(&R.depth)) != h)) g_rs_mixed++;      /* session 9 (SSBU_VK_UI_NATIVE): an unscaled colour target with a scaled depth target: the pass runs WITHOUT depth (counted, reported at exit); PR #8 review: != (not <), above 1.0 the scaled depth is LARGER than the colour */
        else if (dupj >= 0) { if (!w) { w = lvl_(vt->w, target_level(&R.depth)); h = lvl_(vt->h, target_level(&R.depth)); if (vt->rs) { R.pass_rs = 1; R.pass_sx = vt->sx; R.pass_sy = vt->sy; } } }
        else {
            vt_layout_rw(vt, vt->feedback ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
            da.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO; da.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            da.imageView = target_view(&R.depth, vt); da.imageLayout = vt->layout;
            PB_ADD(DPP_PB_VIEW);
            if (vt->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ri.pDepthAttachment = &da;
            if (vt->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) ri.pStencilAttachment = &da;
            if (!w) { w = lvl_(vt->w, target_level(&R.depth)); h = lvl_(vt->h, target_level(&R.depth)); if (vt->rs) { R.pass_rs = 1; R.pass_sx = vt->sx; R.pass_sy = vt->sy; } }
        }
    }
    if (!w) return 0;
    { Tex *c0 = R.ncol ? R.col[0].tex : NULL; fl_pass(w, h, c0 ? (int)c0->b.format : 0, c0 && wintex_is(c0), R.ncol, ri.pDepthAttachment != NULL); }      /* session 13: the flash detector's pass list */
    {   /* session 9, SSBU_VK_UILOG=<n>: every pass begun in the n-th battle frame ("nvn_vk_ui:" lines): its targets, whether the
         * colour target is a texture of the window, and the draws of the frame so far (the next line's number minus this one = its draws) */
        static int uil = -2, np;
        if (uil == -2) uil = getenv("SSBU_VK_UILOG") ? atoi(getenv("SSBU_VK_UILOG")) : -1;
        if (uil > 0 && g_battle_frames == uil) {
            Tex *c0 = R.ncol ? R.col[0].tex : NULL, *dt = R.depth.tex && !R.depth.tex->dead ? R.depth.tex : NULL;
            { extern Tex *g_probe_tex[64]; extern int g_probe_n; int k = 0; while (k < g_probe_n && g_probe_tex[k] != c0) k++; if (c0 && k == g_probe_n && g_probe_n < 64) g_probe_tex[g_probe_n++] = c0; }      /* TEST: read back at the present */
            printf("nvn_vk_ui: pass %d: %d colour, first %dx%d format 0x%x level %d%s%s | depth %dx%d format 0x%x%s | image size of the pass %dx%d | %lld draws so far, %lld dispatches so far\n", np++, R.ncol,
                   c0 ? c0->b.width : 0, c0 ? c0->b.height : 0, c0 ? (int)c0->b.format : 0, c0 ? target_level(&R.col[0]) : 0, c0 && wintex_is(c0) ? " WINDOW TEXTURE" : "", c0 && c0->vk && ((VTex *)c0->vk)->rs ? " (scaled)" : "",
                   dt ? dt->b.width : 0, dt ? dt->b.height : 0, dt ? (int)dt->b.format : 0, dt && dt->vk && ((VTex *)dt->vk)->rs ? " (scaled)" : "", w, h, (long long)R.frame_draws, (long long)R.dispatches);
        }
    }
    {   /* SSBU_VK_RTLOG=1 (track O, resolution scale survey): every distinct render-target size a pass is begun with, with
         * the colour / depth formats and how many passes used it (printed at exit: "nvn_vk_rt:" lines) */
        static int on = -1;
        if (on < 0) on = getenv("SSBU_VK_RTLOG") && atoi(getenv("SSBU_VK_RTLOG"));
        if (on) {
            int cf = R.ncol && R.col[0].tex ? (int)R.col[0].tex->b.format : 0, df = R.depth.tex ? (int)R.depth.tex->b.format : 0, lv = R.ncol && R.col[0].tex ? target_level(&R.col[0]) : R.depth.tex ? target_level(&R.depth) : 0, i;
            for (i = 0; i < g_rtlog_n; i++) if (g_rtlog[i].w == w && g_rtlog[i].h == h && g_rtlog[i].ncol == R.ncol && g_rtlog[i].cf == cf && g_rtlog[i].df == df && g_rtlog[i].lv == lv) break;
            if (i == g_rtlog_n && g_rtlog_n < 256) { g_rtlog[i].w = w; g_rtlog[i].h = h; g_rtlog[i].ncol = R.ncol; g_rtlog[i].cf = cf; g_rtlog[i].df = df; g_rtlog[i].lv = lv; g_rtlog[i].first = nvn_front_frame_next(); g_rtlog_n++; }
            if (i < 256) { g_rtlog[i].n++; if (g_in_fight) g_rtlog[i].fight++; }
        }
    }
    PB_ADD(DPP_PB_REST);
    cmd_begin();                                   /* vt_get may have submitted (ring wrap) */
    ri.renderArea.extent.width = (uint32_t)w; ri.renderArea.extent.height = (uint32_t)h; ri.layerCount = (uint32_t)(R.pass_layers > 1 ? R.pass_layers : 1); ri.colorAttachmentCount = (uint32_t)R.ncol; ri.pColorAttachments = ca;
    if (g_pt_on > 0) { Tex *c0 = R.ncol ? R.col[0].tex : NULL; pt_mark(w, h, R.ncol, c0 ? (int)c0->b.format : 0, ri.pDepthAttachment != NULL, c0 && wintex_is(c0), 0); }
    CKPT_OP("pass begin (first colour view, w, h, colour count)", ca[0].imageView, w, h, R.ncol);
    vkCmdBeginRendering(R.cmd, &ri);
    R.in_pass = 1; R.pass_w = w; R.pass_h = h;
    {   /* pkey_targets would otherwise recompute the target formats (tex_vkfmt included) at every draw of the pass */
        PKey pk; memset(&pk, 0, sizeof pk); pkey_targets_of(&pk, R.ncol, R.col, &R.depth);
        memcpy(R.pk_cfmt, pk.cfmt, sizeof R.pk_cfmt); R.pk_dfmt = pk.dfmt; R.pk_ncolor = pk.ncolor; R.pk_samples = pk.samples; R.pk_valid = 1;
    }
    PB_ADD(DPP_PB_BEGIN);
    if (g_dprof > 0) g_pb_passes++;
    return 1;
}

/* ---------------------------------------------------------------- draws */
static int set_recycle_on(void) { static int on = -1; if (on < 0) on = !(getenv("SSBU_VK_SETRECYCLE") && !atoi(getenv("SSBU_VK_SETRECYCLE"))); return on; }
static void ub_pool_make(UBin *u, int which) {
    VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 32768}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 32768}};
    (void)which;
    VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = 8192; pi.poolSizeCount = 2; pi.pPoolSizes = ps;
    if (u->npool == (int)(sizeof u->pool / sizeof u->pool[0])) vkd_fail("more than %d recycled descriptor pools for one slot", (int)(sizeof u->pool / sizeof u->pool[0]));
    VKC(vkCreateDescriptorPool(V.device, &pi, NULL, &u->pool[u->npool++]));
}
static VkDescriptorSet ub_set_alloc(UBin *u, int which, VkDescriptorSetLayout layout) {
    if (u->head < u->n) { g_ub_hit++; R.sets_reused++; return u->set[u->head++]; }
    if (u->ipool >= u->npool) ub_pool_make(u, which);
    VkDescriptorSetLayout lays[UB_BATCH];
    VkDescriptorSet batch[UB_BATCH];
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    for (int i = 0; i < UB_BATCH; i++) lays[i] = layout;
    ai.descriptorPool = u->pool[u->ipool]; ai.descriptorSetCount = UB_BATCH; ai.pSetLayouts = lays;
    VkResult r = vkAllocateDescriptorSets(V.device, &ai, batch);
    while (r != VK_SUCCESS) {
        if (r != VK_ERROR_OUT_OF_POOL_MEMORY && r != VK_ERROR_FRAGMENTED_POOL) vk_fatal("vkAllocateDescriptorSets (recycled)", r);
        printf("nvn_vk: recycled set batch failed (which %d, pool %d, %d sets, %u descriptors, result %d); making another pool\n", which, u->ipool, UB_BATCH, which ? 132u * UB_BATCH : 66u * UB_BATCH, (int)r); fflush(stdout);
        ub_pool_make(u, which); u->ipool = u->npool - 1; ai.descriptorPool = u->pool[u->ipool];
        r = vkAllocateDescriptorSets(V.device, &ai, batch);
    }
    if (u->n + UB_BATCH > u->cap) {
        int cap = u->cap ? u->cap * 2 : UB_BATCH;
        while (cap < u->n + UB_BATCH) cap *= 2;
        VkDescriptorSet *p = (VkDescriptorSet *)realloc(u->set, (size_t)cap * sizeof *p);
        if (!p) vkd_fail("out of memory growing the recycled descriptor-set list");
        u->set = p; u->cap = cap;
    }
    memcpy(u->set + u->n, batch, sizeof batch);
    g_ub_new += UB_BATCH; R.sets += UB_BATCH;
    u->head = u->n + 1; u->n += UB_BATCH;
    return batch[0];
}
static VkDescriptorSet set_alloc(VkDescriptorSetLayout layout) {
    Slot *s = &R.slot[R.cur];
    if (set_recycle_on() && g_udl[0]) {
        int which = layout == g_udl[0] ? 0 : layout == g_udl[1] ? 1 : -1;
        if (which >= 0) return ub_set_alloc(&g_ub[R.cur][which], which, layout);
    }
    VkDescriptorSet set;
    /* TEST ONLY, SSBU_VK_TEST bit 2048: pools fill up by the bytes Mesa's RADV charges for the stage libraries' two layouts (bit 4096: pools a quarter of that size). NVIDIA's driver does not stop at a pool's sizes, so this is how the limit shows there (issue #45) */
    static int strict = -1;
    if (strict < 0) strict = getenv("SSBU_VK_TEST") ? atoi(getenv("SSBU_VK_TEST")) & 6144 : 0;
    const uint32_t need = !strict ? 0u : layout == g_udl[0] ? 66u * 16u : layout == g_udl[1] ? 640u * 96u : 0u;
    for (;;) {
        if (s->ipool < s->npool) {
            if (s->ipool + 1 > g_pool_peak) g_pool_peak = s->ipool + 1;
            if (strict) { if (s->pool_bytes + need > (strict & 4096 ? 950272u : 3801088u)) { s->pool_bytes = 0; s->ipool++; continue; } s->pool_bytes += need; }
            VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            ai.descriptorPool = s->pool[s->ipool]; ai.descriptorSetCount = 1; ai.pSetLayouts = &layout;
            VkResult r = vkAllocateDescriptorSets(V.device, &ai, &set);
            if (r == VK_SUCCESS) { R.sets++; return set; }
            if (r != VK_ERROR_OUT_OF_POOL_MEMORY && r != VK_ERROR_FRAGMENTED_POOL) vk_fatal("vkAllocateDescriptorSets", r);
            s->ipool++;
            continue;
        }
        if (s->npool == NPOOL) vkd_fail("more than %d descriptor pools in one command buffer", NPOOL);
        VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 32768}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 32768}};
        VkDescriptorPoolCreateInfo pi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pi.maxSets = 8192; pi.poolSizeCount = 2; pi.pPoolSizes = ps;
        VKC(vkCreateDescriptorPool(V.device, &pi, NULL, &s->pool[s->npool++]));
    }
}
static struct { uint64_t key; VkDescriptorSet set; uint64_t gen; VkDescriptorSetLayout dl; int n, off; } g_tset[NSLOT][4096]; /* texture sets per live descriptor-pool slot */
static struct { VTex *d2, *d1, *d3; VkImageView v[7]; } g_dummy;
typedef struct { VkImageView view; VkSampler smp; VkImageLayout layout; uint64_t id; } TexDesc;
static TexDesc g_dtex[640], g_fd_list[640];
static TexDesc g_tset_list[NSLOT][32768]; /* full-list checks; entries survive command-buffer changes until their slot resets */
typedef struct { VkBuffer buf; uint64_t off, range; uint32_t binding; } BufDesc;   /* one set-0 write (buffer, offset, range, binding) */
static struct { uint64_t key; VkDescriptorSet set; uint64_t gen; VkDescriptorSetLayout dl; int n, off; } g_bset[NSLOT][2048]; /* buffer sets per slot, as g_tset for textures */
static BufDesc g_bset_list[NSLOT][16384];
static int buf_desc_list_equal(const BufDesc *a, const BufDesc *b, int n) {
    for (int i = 0; i < n; i++) if (a[i].buf != b[i].buf || a[i].off != b[i].off || a[i].range != b[i].range || a[i].binding != b[i].binding) return 0;
    return 1;
}
static int tex_desc_list_equal(const TexDesc *a, const TexDesc *b, int n) {
    for (int i = 0; i < n; i++)
        if (a[i].view != b[i].view || a[i].smp != b[i].smp || a[i].layout != b[i].layout || a[i].id != b[i].id) return 0;
    return 1;
}
static int g_ndtex;
/* ---- PR #32: the device loss report. vk_fatal (nvn_vk.c) calls vkd_lost_report once on VK_ERROR_DEVICE_LOST, before the
 * process ends with code 5. What it can say:
 *   - VK_EXT_device_fault (enabled wherever the driver lists it; nothing is called until a loss): the driver's description of
 *     the fault, its address records (read / write / execution of an invalid address) and its vendor records;
 *   - SSBU_VK_CHECKPOINTS=1 (off by default; VK_NV_device_diagnostic_checkpoints, NVIDIA only): a marker before most commands
 *     (every draw and dispatch, layout changes, uploads, the clear of a new image, pass begin / end, copies into and read-backs
 *     of textures, resolves, blits, attachment and texture clears, the progress-bar and present blits, the end of every command
 *     buffer; NOT the track-O upload / read-back, the reduction blits, the overlay clears, vkCmdCopyBuffer or the masked stencil
 *     clear, which their neighbours bracket), each with a record of the command; after a loss the queue says which markers
 *     reached the top and the bottom of the pipe, which names what the GPU was executing.
 * With the markers off the draw path does nothing more than before (every addition here is behind D.has_ckpt). */
typedef struct { uint16_t fmt, w, h, d; uint8_t lv, target, dim, unit, stage, dummy; } DTexInfo;      /* what a draw sampled: one entry per entry of g_dtex */
static DTexInfo g_dtex_info[sizeof g_dtex / sizeof g_dtex[0]];      /* one per entry: 140 overflowed with TEX.B arrays (128 slots each), markers on */
typedef struct { LONG64 frame; uint32_t seq; uint8_t kind, prim, itype, ntex; int prog; uint32_t vs, fs; uint64_t vs_hb, fs_hb; uint32_t count, inst, first; int32_t base; uint64_t serial; const char *what; uint64_t obj; DTexInfo tex[12]; } DrawRec;
#define DREC_N 16384
static DrawRec g_drec[DREC_N];                     /* 256 bytes a record, a ring (zero-filled: only the pages written take memory) */
static uint32_t g_drec_seq;
static VStage *g_dvs, *g_dfs;                      /* the stages of the draw draw_prepare prepared last */
static void ckpt_mark(int kind, unsigned prim, uint32_t count, uint32_t inst, uint32_t first, int32_t base, unsigned itype) {      /* D.has_ckpt; kind: 0 draw, 1 indexed draw, 2 dispatch */
    uint32_t seq = ++g_drec_seq;
    DrawRec *d = &g_drec[seq % DREC_N];
    memset(d, 0, sizeof *d);
    d->seq = seq; d->frame = nvn_front_frame_next(); d->kind = (uint8_t)kind; d->prim = (uint8_t)prim; d->itype = (uint8_t)itype; d->count = count; d->inst = inst; d->first = first; d->base = base;
    d->serial = R.serial + 1;
    if (kind != 2) {
        d->prog = R.prog[1] ? R.prog[1]->serial : R.prog[0] ? R.prog[0]->serial : -1;
        if (g_dvs) { d->vs = g_dvs->id; d->vs_hb = g_dvs->hb; }
        if (g_dfs) { d->fs = g_dfs->id; d->fs_hb = g_dfs->hb; }
        d->ntex = (uint8_t)(g_ndtex < 12 ? g_ndtex : 12);
        memcpy(d->tex, g_dtex_info, sizeof d->tex[0] * d->ntex);
    } else d->prog = R.prog[5] ? R.prog[5]->serial : -1;
    vkCmdSetCheckpointNV(R.cmd, (void *)(uintptr_t)seq);
}
static void ckpt_op(const char *what, uint64_t obj, int a, int b, int c) {      /* through CKPT_OP (D.has_ckpt) */
    if (!R.cmd) return;
    uint32_t seq = ++g_drec_seq;
    DrawRec *d = &g_drec[seq % DREC_N];
    memset(d, 0, sizeof *d);
    d->seq = seq; d->frame = nvn_front_frame_next(); d->kind = 3; d->what = what; d->obj = obj; d->count = (uint32_t)a; d->inst = (uint32_t)b; d->first = (uint32_t)c; d->serial = R.serial + 1;
    vkCmdSetCheckpointNV(R.cmd, (void *)(uintptr_t)seq);
}
static void drec_print(const char *tag, uint32_t seq) {
    DrawRec *d = &g_drec[seq % DREC_N];
    if (d->seq != seq) { printf("nvn_vk_lost: %s: marker %u (no record)\n", tag, seq); return; }
    if (d->kind == 3) { printf("nvn_vk_lost: %s: marker %u, frame %lld, submission %llu, %s: object %llx, %d %d %d\n", tag, seq, (long long)d->frame, (unsigned long long)d->serial, d->what, (unsigned long long)d->obj, (int)d->count, (int)d->inst, (int)d->first); return; }
    printf("nvn_vk_lost: %s: marker %u, frame %lld, submission %llu, %s prim %u count %u instances %u first %u base %d, program #%d, stages %u (%016llx) / %u (%016llx), textures:",
           tag, seq, (long long)d->frame, (unsigned long long)d->serial, d->kind == 2 ? "DISPATCH" : d->kind ? "indexed draw" : "draw", d->prim, d->count, d->inst, d->first, d->base, d->prog,
           d->vs, (unsigned long long)d->vs_hb, d->fs, (unsigned long long)d->fs_hb);
    for (int i = 0; i < d->ntex; i++) {
        DTexInfo *t = &d->tex[i];
        printf(" [%s%u kind %u: fmt 0x%x %ux%ux%u lv %u target %u%s]", t->stage ? "f" : "v", t->unit, t->dim, t->fmt, t->w, t->h, t->d, t->lv, t->target, t->dummy ? " DUMMY" : "");
    }
    printf("\n");
}
static void vkd_lost_report(void) {                /* nvn_vk.c vk_fatal: once, whichever thread lost the device first */
    static volatile LONG once;
    if (InterlockedExchange(&once, 1)) return;
    printf("nvn_vk_lost: the device is lost; submissions made %llu, seen finished %llu\n", (unsigned long long)R.serial, (unsigned long long)R.done);
    if (D.has_fault && vkGetDeviceFaultInfoEXT) {  /* the entry points are loaded in vkd_init: a loss before it reports nothing */
        VkDeviceFaultCountsEXT c = {VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT};
        VkResult r = vkGetDeviceFaultInfoEXT(V.device, &c, NULL);
        printf("nvn_vk_lost: vkGetDeviceFaultInfoEXT: %s, %u address records, %u vendor records\n", vk_result_name(r), c.addressInfoCount, c.vendorInfoCount);
        if (r == VK_SUCCESS || r == VK_INCOMPLETE) {
            VkDeviceFaultInfoEXT fi = {VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT};
            fi.pAddressInfos = calloc(c.addressInfoCount + 1, sizeof *fi.pAddressInfos); fi.pVendorInfos = calloc(c.vendorInfoCount + 1, sizeof *fi.pVendorInfos);
            c.vendorBinarySize = 0;
            if (fi.pAddressInfos && fi.pVendorInfos) {
                r = vkGetDeviceFaultInfoEXT(V.device, &c, &fi);
                static const char *const k_at[7] = {"none", "READ OF AN INVALID ADDRESS", "WRITE TO AN INVALID ADDRESS", "EXECUTION OF AN INVALID ADDRESS", "instruction pointer unknown", "instruction pointer invalid", "instruction pointer of a fault"};
                printf("nvn_vk_lost: fault: \"%s\" (%s)\n", fi.description, vk_result_name(r));
                for (uint32_t i = 0; i < c.addressInfoCount; i++)
                    printf("nvn_vk_lost:   address record %u: %s, address 0x%llx (precision 0x%llx)\n", i, fi.pAddressInfos[i].addressType < 7 ? k_at[fi.pAddressInfos[i].addressType] : "?",
                           (unsigned long long)fi.pAddressInfos[i].reportedAddress, (unsigned long long)fi.pAddressInfos[i].addressPrecision);
                for (uint32_t i = 0; i < c.vendorInfoCount; i++)
                    printf("nvn_vk_lost:   vendor record %u: %s, code 0x%llx, data 0x%llx\n", i, fi.pVendorInfos[i].description, (unsigned long long)fi.pVendorInfos[i].vendorFaultCode, (unsigned long long)fi.pVendorInfos[i].vendorFaultData);
            }
        }
    }
    if (D.has_ckpt && vkGetQueueCheckpointDataNV) {
        uint32_t n = 0, top = 0, bottom = 0, mn = ~0u, mx = 0;
        VkCheckpointDataNV cd[32];
        vkGetQueueCheckpointDataNV(V.queue, &n, NULL);
        if (n > 32) n = 32;
        for (uint32_t i = 0; i < n; i++) { memset(&cd[i], 0, sizeof cd[i]); cd[i].sType = VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV; }
        vkGetQueueCheckpointDataNV(V.queue, &n, cd);
        printf("nvn_vk_lost: %u checkpoints reported; the last marker recorded is %u\n", n, g_drec_seq);
        for (uint32_t i = 0; i < n; i++) {
            uint32_t m = (uint32_t)(uintptr_t)cd[i].pCheckpointMarker;
            printf("nvn_vk_lost: checkpoint at pipeline stage 0x%x: marker %u\n", (unsigned)cd[i].stage, m);
            if (cd[i].stage == VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT) top = m;
            if (cd[i].stage == VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT) bottom = m;
            if (m < mn) mn = m;
            if (m > mx) mx = m;
        }
        if (n && !top) top = mx;
        if (n && !bottom) bottom = mn;
        /* a marker that reached a stage = everything recorded BEFORE it passed that stage: the commands between the last
         * marker that reached the bottom of the pipe and the last one that reached the top are the ones that may not have finished */
        if (bottom) for (uint32_t m = bottom > 12 ? bottom - 12 : 1; m < bottom; m++) drec_print("finished", m);
        for (uint32_t m = bottom ? bottom : 1; top && m <= top + 6 && m <= bottom + 60; m++) drec_print(m <= top ? "STARTED, MAY NOT HAVE FINISHED" : "after the last started", m);
        if (top > bottom + 60) drec_print("the last marker that reached the top of the pipe", top);      /* beyond the range printed above */
    }
    fflush(stdout);
}
/* 2026-10-21, AMD render bugs (four players on AMD RX 6700 XT / 6750 XT / 9070 XT and an integrated Radeon: stages dark,
 * posterized or in a white haze; NVIDIA and Intel fine): every frame some stage effects (fog, soft particles: nvn_vk_fb lines)
 * sample the depth target that is bound to the pass. That was done by keeping the depth image in GENERAL layout, attached
 * and sampled at once (a feedback loop). Legal for reads, but AMD's depth compression is the suspect. With depth_copy_on()
 * (AMD by default; SSBU_VK_DEPTHCOPY=1 / 0 forces it) the depth is instead copied once per target binding into a shadow
 * image of the same format, which the shader samples; the depth target itself stays in its attachment layout. */
static int depth_copy_on(void) {
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("SSBU_VK_DEPTHCOPY");
        /* 2026-12-25: tried ON everywhere for the reported shadow flicker (issues #2/#29/#34) - NOT the cause: the
         * flicker persisted in a same-route capture (F12 at frame 2487, game_20261225_035015.log) while the island
         * windows fell from ~50-58 fps to 27.3 (each retake ends the pass). Back to AMD, as 2026-10-21; =1 forces it. */
        on = e && e[0] ? atoi(e) != 0 : V.props.vendorID == 0x1002;
        printf("nvn_vk: depth targets sampled while bound: %s (%s)\n", on ? "a copy is sampled" : "sampled in place (GENERAL layout)", e && e[0] ? "SSBU_VK_DEPTHCOPY" : "the default");
    }
    return on;
}
/* 2026-11-05, Intel Iris Xe (issue #41): speckles along a Mii's hair. The Mii passes sample the colour target they draw into (blue: a
 * mask they discard on), and in GENERAL layout what that reads is the driver's business; NVIDIA's gives the right values. With
 * colour_copy_on() (Intel by default; SSBU_VK_COLORCOPY=1 / 0 forces it) such a draw samples a copy, as OpenGL's
 * feedback_guard does: before each draw into one target (the refraction pass reads texels it writes). For several
 * targets the copy used to be taken once, trusting the draw to write its sampled texels back unchanged — it does not
 * always, and the stale copy is what speckled the hair (issue #41, still seen on 1.0.3): the copy is now retaken
 * before every such draw, on Intel only the default (later narrowed to the bound level the sampler reads, #41
 * follow-up: a pass bound above level 0 was left sampling the bound image in place). Mip chains (level n from
 * the ones below) read other texels: left as they are. */
static int g_ccopy = -1, g_cc_used;
static int colour_copy_on(void) {
    if (g_ccopy < 0) {
        const char *e = getenv("SSBU_VK_COLORCOPY");
        /* 2026-12-25: tried ON everywhere for the reported glow/shadow flicker (issues #2/#29/#34) - NOT the cause:
         * the flicker persisted in a same-route capture (F12 at frame 2487, game_20261225_035015.log) and the island
         * windows fell from ~50-58 fps to 27.3. Back to Intel, as issue #41; =1 forces it. */
        g_ccopy = e && e[0] ? atoi(e) != 0 : V.props.vendorID == 0x8086;
        printf("nvn_vk: colour targets sampled while bound: %s (%s)\n", g_ccopy ? "a copy is sampled" : "sampled in place (GENERAL layout)", e && e[0] ? "SSBU_VK_COLORCOPY" : "the default");
    }
    return g_ccopy;
}
static VTex *depth_shadow(VTex *vt) {                  /* the copy of target vt (depth, or colour: colour_copy_on), up to date for this binding; the pass is ended */
    VTex *sh = vt->shadow;
    if (!sh) {
        VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        VkMemoryRequirements rq;
        sh = calloc(1, sizeof *sh);
        *sh = *vt; sh->views = NULL; sh->next = sh->prev = NULL; sh->shadow = NULL; sh->feedback = 0;
        ci.imageType = VK_IMAGE_TYPE_2D; ci.format = vt->fmt; ci.extent.width = (uint32_t)vt->w; ci.extent.height = (uint32_t)vt->h; ci.extent.depth = 1;
        ci.mipLevels = (uint32_t)vt->levels; ci.arrayLayers = (uint32_t)vt->layers; ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT; ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vt->aspect == VK_IMAGE_ASPECT_COLOR_BIT) ci.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;      /* (views of another format, as vt's) */
        VkResult r = vkCreateImage(V.device, &ci, NULL, &sh->img);
        if (r != VK_SUCCESS) vkd_fail("vkCreateImage (depth copy %dx%d format %d): %s", vt->w, vt->h, (int)vt->fmt, vk_result_name(r));
        vkGetImageMemoryRequirements(V.device, sh->img, &rq);
        sh->mem = vmem_alloc(rq, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
        VKC(vkBindImageMemory(V.device, sh->img, sh->mem.mem, sh->mem.off));
        sh->layout = VK_IMAGE_LAYOUT_UNDEFINED;
        vt->shadow = sh; R.images++; R.images_live++;
    }
    if (!vt->shadow_ok) {
        VkImageCopy rg[32];
        int n = 0;
        vt_layout(vt, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        vt_layout(sh, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        for (int l = 0; l < vt->levels && n < 30; l++)
            for (int a = 0; a < 3; a++) {
                VkFlags bit = a == 2 ? VK_IMAGE_ASPECT_COLOR_BIT : a ? VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
                if (!(vt->aspect & bit)) continue;
                memset(&rg[n], 0, sizeof rg[n]);
                rg[n].srcSubresource.aspectMask = rg[n].dstSubresource.aspectMask = bit;
                rg[n].srcSubresource.mipLevel = rg[n].dstSubresource.mipLevel = (uint32_t)l;
                rg[n].srcSubresource.layerCount = rg[n].dstSubresource.layerCount = (uint32_t)vt->layers;
                rg[n].extent.width = (uint32_t)lvl_(vt->w, l); rg[n].extent.height = (uint32_t)lvl_(vt->h, l); rg[n].extent.depth = 1;
                n++;
            }
        vkCmdCopyImage(R.cmd, vt->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, sh->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, (uint32_t)n, rg);
        vt->shadow_ok = 1;
        g_depth_copies++;
    }
    vt_layout(sh, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return sh;
}
/* The image view and sampler of one declared sampler of stage s. May end the pass (upload, layout change). */
/* The mip level t is bound at as a colour target, or -1. Issue #41: the sampled-while-bound copy below used to
 * require level 0, so a pass bound at a higher level (the hair/refraction pass may be one) fell through to sampling
 * the bound image in place in GENERAL layout - undefined values on Intel, the speckle mechanism. The copy takes
 * every level (depth_shadow), so any bound level whose texels the sampler actually reads (checked at the call
 * site against the sampler view's range) can take the copy instead; draws reading other levels of the texture
 * (mip chains) keep sampling in place. */
static int bound_colour_level(const Tex *t) { for (int k = 0; k < R.ncol; k++) if (R.col[k].tex == t) return target_level(&R.col[k]); return -1; }
static uint32_t g_bx[6][MX_BX];                     /* TEX.B on Vulkan: the candidate handles of the draw, per stage (0xffffffff = none) */
static uint32_t g_bx_force;                         /* resolve_sampler of a TEX.B array slot: the candidate's handle */
static void resolve_sampler(int s, VStage *v, int i);
static int g_bx_n[6] = {MX_BX, MX_BX, MX_BX, MX_BX, MX_BX, MX_BX};      /* candidates bx_scan found per stage (MX_BX: not known) */
static LONG64 g_bx_calls, g_bx_hit, g_bx_wwhit, g_bx_wwmiss, g_bx_genmiss, g_bx_rangemiss, g_bx_hint, g_bx_fallback, g_bx_strides, g_bx_words, g_bx_gather_t, g_bx_blscan_t, g_bx_memo_t;   /* DRAWPROF: bx_scan split + memo outcomes */
static int stage_texb(const VStage *v) {           /* the stage declares a TEX.B sampler (unit 128 +): only then are the candidates read */
    for (int i = 0; i < v->nsmp; i++) if (v->smp[i].unit >= 128) return 1;
    return 0;
}
static void resolve_stage(int s, VStage *v) {     /* every sampler of the stage; a TEX.B array (unit 128 +) takes MX_BX slots, one per candidate */
    for (int i = 0; i < v->nsmp; i++)
        if (v->smp[i].unit >= 128) {
            int k = 0;
            if (g_dprof > 0) g_dprof_bx_cand += g_bx_n[s] < MX_BX ? g_bx_n[s] : 0;
            for (; k < MX_BX && k <= g_bx_n[s]; k++) { g_bx_force = g_bx[s][k]; resolve_sampler(s, v, i); }
            /* the empty slots (handle 0xffffffff) after the first all hold its dummy: copied, not resolved again (128
             * resolutions per TEX.B draw were most of the render thread with 70 Miis, 2026-11-03) */
            for (int first = g_ndtex - 1; k < MX_BX; k++) g_dtex[g_ndtex++] = g_dtex[first];
        } else resolve_sampler(s, v, i);
}
static int resmemo_on(void);
static int bx_cmp(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }
static void bx_c2_publish(int s, const uint32_t *h) {   /* the candidate words of R.c2[s]: bump its version only on a real change */
    uint32_t *c2w = (uint32_t *)R.c2[s] + 224;
    if (memcmp(c2w, h, sizeof g_bx[s])) { memcpy(c2w, h, sizeof g_bx[s]); g_c2_ver[s]++; }
}
static void bx_scan(int s, const VStage *v) {      /* TEX.B on Vulkan: the bindless handles in the stage's constant buffers are its candidates (MX_BX, sorted: the shader searches them) */
    static uint32_t words[16384], tmp[MX_BX + 1];
    uint32_t *c2w = (uint32_t *)R.c2[s] + 224;
    int n = 0, m = 0;
    if (!(v->cbufs & 1)) { g_bx_n[s] = MX_BX; return; }
    /* The handles in the same ranges of constant buffers are the same within a batch (R.gen): the shadow and the colour pass
     * of a model, its materials. 4-6 % of the render thread on the island. R.gen bumps at every guest write, so a gen-keyed
     * memo almost never hits (measured: 100% of calls): SSBU_VK_BXWW (default on) also accepts the entry when nothing that
     * could change the scan happened since it: the ranges' write-watch stamps are the same, no handle was inserted into
     * the bindless table since the scan, and the table was not rebuilt (eviction). Insert sequence, eviction generation
     * and stamps are taken BEFORE the scan, so a write or insertion during it fails the next validation and rescans.
     * (A bloom filter of the scanned words plus the insert log would also accept entries after unrelated inserts, but
     * building it costs on every miss and inserts between repeats are often in the hundreds: measured ~20% hits for
     * ~6 us of validation a call, not clearly better than this. =0: gen only, as before.) */
    typedef struct { const VStage *v; uint64_t a[8], z[8], stamp[8], blseq, evgen; uint32_t gen; int np, n; uint32_t h[MX_BX]; } BxMemo;
    static BxMemo memo[1024];
    BxMemo *me = NULL;
    static int bxww = -1;
    if (bxww < 0) bxww = !(getenv("SSBU_VK_BXWW") && !atoi(getenv("SSBU_VK_BXWW")));
    LONG64 _bt0 = g_dprof > 0 ? tk() : 0;
    if (g_dprof > 0) g_bx_calls++;
    if (resmemo_on()) {
        uint64_t a[8], z[8], hk = (uint64_t)(uintptr_t)v * 0x9E3779B97F4A7C15ULL;
        int np = 0;
        for (unsigned b = 3; b < 18; b++) {
            const Range *r = &R.ubo[s][b - 3];
            if (!(v->cbufs >> b & 1) || !r->addr || !r->size) continue;
            if (np == 8) { np = -1; break; }
            a[np] = r->addr; z[np++] = r->size;
            hk = (hk ^ r->addr ^ (r->size << 40)) * 0x9E3779B97F4A7C15ULL;
        }
        if (np >= 0) {
            me = &memo[hk >> 54];
            const int ranges_match = me->v == v && me->np == np && !memcmp(me->a, a, sizeof a[0] * (size_t)np) && !memcmp(me->z, z, sizeof z[0] * (size_t)np);
            if (ranges_match && me->gen == R.gen) {
                if (g_dprof > 0) { g_bx_hit++; g_bx_memo_t += tk() - _bt0; }
                memcpy(g_bx[s], me->h, sizeof me->h); bx_c2_publish(s, me->h);
                g_bx_n[s] = me->n;
                return;
            }
            if (g_dprof > 0) { if (ranges_match) g_bx_genmiss++; else g_bx_rangemiss++; }
            if (ranges_match && bxww && me->blseq == nvn_front_bl_ins_seq() && me->evgen == nvn_front_bl_evict_gen()) {
                int ok = 1;
                for (int i = 0; i < np; i++) {   /* newest <= the fill's stamp is equality here: the stamps only grow (SSBU_VK_WWLE=0: the exact stamp) */
                    int bad;
                    if (wwle_on()) bad = nvn_front_range_kept_le(a[i], z[i], me->stamp[i]) != 1;
                    else { const uint64_t st = nvn_front_range_keep(a[i], z[i]); bad = !st || st != me->stamp[i]; }
                    if (bad) { ok = 0; break; }
                }
                if (ok) {
                    if (g_dprof > 0) { g_bx_wwhit++; g_bx_memo_t += tk() - _bt0; }
                    me->gen = R.gen;
                    memcpy(g_bx[s], me->h, sizeof me->h); bx_c2_publish(s, me->h);
                    g_bx_n[s] = me->n;
                    return;
                }
                if (g_dprof > 0) g_bx_wwmiss++;
            }
            me->gen = 0; me->v = v; me->np = np; memcpy(me->a, a, sizeof a[0] * (size_t)np); memcpy(me->z, z, sizeof z[0] * (size_t)np);
            me->blseq = bxww ? nvn_front_bl_ins_seq() : 0;
            me->evgen = bxww ? nvn_front_bl_evict_gen() : 0;
            for (int i = 0; i < np; i++) me->stamp[i] = bxww ? nvn_front_range_keep(a[i], z[i]) : 0;
        }
    }
    if (g_dprof > 0) g_bx_memo_t += tk() - _bt0;
    if (v->bx_hint[0]) {                           /* the translator saw the loads that give the handles (cbuf, offset): those positions of every
                                                    * record, at the smallest record stride (16 .. 4096) whose distinct handles fit (a larger one is a subset) */
        if (g_dprof > 0) g_bx_hint++;
        for (unsigned stride = 16; stride <= 4096; stride <<= 1) {
            m = 0;
            if (g_dprof > 0) g_bx_strides++;
            for (int q = 0; q < 8 && v->bx_hint[q] && m <= MX_BX; q++) {
                uint32_t hn = v->bx_hint[q] - 1u, b = hn >> 16, off = hn & 0xffffu;
                const Range *r = b >= 3 && b < 18 ? &R.ubo[s][b - 3] : NULL;
                size_t nw = 0, lim;
                if (!r || !r->addr || !r->size) continue;
                lim = r->size < 65536 ? (size_t)r->size : 65536;
                LONG64 _gt0 = g_dprof > 0 ? tk() : 0;
                for (size_t pos = (off % stride) & ~3u; pos + 4 <= lim && nw < 16384; pos += stride) memcpy(&words[nw++], (const uint8_t *)P(r->addr) + pos, 4);
                if (g_dprof > 0) { g_bx_gather_t += tk() - _gt0; g_bx_words += (LONG64)nw; _gt0 = tk(); }
                nvn_front_bl_scan(words, nw, tmp, &m, MX_BX + 1);
                if (g_dprof > 0) g_bx_blscan_t += tk() - _gt0;
            }
            if (m <= MX_BX) break;
        }
        n = m < MX_BX ? m : MX_BX;                 /* (none fit: the first MX_BX of the largest stride) */
        memcpy(g_bx[s], tmp, sizeof tmp[0] * (size_t)n);
    }
    else for (unsigned b = 3; b < 18 && n < MX_BX; b++) {
        const Range *r = &R.ubo[s][b - 3];
        if ((v->cbufs >> b & 1) && r->addr && r->size) {
            LONG64 _gt0 = g_dprof > 0 ? tk() : 0;
            const size_t _nw = (size_t)(r->size < 65536 ? r->size : 65536) / 4;
            nvn_front_bl_scan((const uint32_t *)P(r->addr), _nw, g_bx[s], &n, MX_BX);
            if (g_dprof > 0) { g_bx_blscan_t += tk() - _gt0; g_bx_words += (LONG64)_nw; g_bx_fallback++; }
        }
    }
    if (m > MX_BX || n == MX_BX) { static int said; if (!said++) printf("nvn_vk: a TEX.B draw has %d or more bindless handles in its constant buffers: only %d can be sampled\n", MX_BX, MX_BX); }
    qsort(g_bx[s], (size_t)n, sizeof g_bx[s][0], bx_cmp);
    for (int k = n; k < MX_BX; k++) g_bx[s][k] = 0xffffffffu;
    bx_c2_publish(s, g_bx[s]);
    g_bx_n[s] = n;
    if (me) { memcpy(me->h, c2w, sizeof me->h); me->n = n; me->gen = R.gen; }
}
/* Most draws sample textures a draw before them sampled: within a batch (R.gen) a handle's view and sampler stay what they were
 * while its image is in the same layout and is no target of the pass (resolve_sampler: a look in the pool under its lock, the
 * texture's checks, its view list, the sampler's hash, for every sampler of every draw: 13 % of the render thread with 70 Miis).
 * SSBU_VK_RESMEMO=0 off, 2 in-run A/B (off in the odd 300-frame windows); also bx_scan's memo.
 * SSBU_VK_RESMEMO_XB (default on, =0 off): R.gen bumps at every guest write, so a gen-only hit almost never survives into the
 * next batch (0.39 misses a draw at ~1.8 us each on the island, mostly vt_get's first tex_changed look). An entry whose texture
 * was stamp-kept at the fill (nvn_front_range_keep != 0, taken after vt_get synced it) also hits across generations while the
 * pool still resolves the handle to the same Tex, View and sampler params, the image is still the same VTex (its layout is
 * transitioned back to the stored sampled one if it moved, as the miss path does), the texture is no pass target, alias,
 * dirty or decoding, and its pages' newest write stamp has not passed the fill's (bx_scan's SSBU_VK_BXWW rule, for one
 * texture; a fill whose stamp probe was not trusted yet stores the global stamp counter, which any later-stamped write also
 * passes). A hit refreshes gen, so repeats in the batch take the gen fast path. */
typedef struct { uint64_t nh; const void *tp, *sp; Tex *t; VTex *vt; VkImageView view; VkSampler smp; VkImageLayout layout; uint64_t view_id; uint64_t stamp; View pview; SamplerParams spm; int has_sp; uint32_t gen; int dim; } RsMemo;
static RsMemo g_rsm[16384];   /* direct-mapped: a bigger table only reduces collisions (entries are fully revalidated) */
static int resmemo_on(void) {
    static int mode = -1;
    if (mode < 0) mode = getenv("SSBU_VK_RESMEMO") ? atoi(getenv("SSBU_VK_RESMEMO")) : 1;
    return mode == 1 || (mode == 2 && !((nvn_front_frame_next() / 300) & 1));
}
static int resmemo_xb(void) {   /* 1 on (default), 0 off, 2 in-run A/B (off in the odd 300-frame windows, as SSBU_VK_RESMEMO=2) */
    static int mode = -1;
    if (mode < 0) { const char *e = getenv("SSBU_VK_RESMEMO_XB"); mode = e ? atoi(e) : 1; }
    return mode == 1 || (mode == 2 && !((nvn_front_frame_next() / 300) & 1));
}
static LONG64 g_res_hit_t, g_res_miss_t, g_res_handle_t, g_res_miss_n;   /* DRAWPROF: memo hit vs miss cost in resolve_sampler */
static LONG64 g_res_xb_t, g_res_xb_n;   /* DRAWPROF: cross-batch (SSBU_VK_RESMEMO_XB) hits */
static LONG64 g_res_vtget_t, g_res_eview_t, g_res_layout_t, g_res_view_t, g_res_smp_t, g_res_out_store, g_res_out_ok, g_res_out_shadow, g_res_out_dummy, g_res_out_none;   /* DRAWPROF: miss-path segments + outcomes */
static LONG64 g_pre_texb_t, g_pre_bx_t;   /* DRAWPROF: textures-window pre segments (stage_texb, bx_scan) */
static LONG64 g_tex_pre_t, g_tex_post_t;   /* DRAWPROF: textures window before/after resolve_stage */
/* The sampler for one texture binding: as the OpenGL path (handle_make, nvn_gl.c), a comparison sampler shared with a
 * colour texture loses its compare mode there (in GL it made the colour texture incomplete, reading (0,0,0,1) - the
 * island sun mask; in Vulkan compareEnable is only defined for depth/stencil views). Depth and depth-stencil formats
 * (Fmt kinds 1 and 3, after the view's format override) keep the game's compare mode. */
static VkSampler sampler_for(const SamplerParams *p, Tex *t, const View *view) {
    if (!t || !p->cmode) return sampler_get(p);
    Fmt cf;
    int ef = (view->set & 0x84) == 0x84 && view->format ? view->format : t->b.format;
    if (!nvn_front_fmt(ef, &cf) || cf.kind == 1 || cf.kind == 3) return sampler_get(p);
    SamplerParams q = *p;
    q.cmode = 0;
    return sampler_get(&q);
}
static void resolve_sampler(int s, VStage *v, int i) {
    LONG64 rt0 = g_dprof > 0 ? tk() : 0;
    if (g_dprof > 0) g_dprof_smp++;
    unsigned u = v->smp[i].unit;
    Tex *t = NULL;
    View view;
    SamplerParams sp;
    const uint64_t rm_nh = u >= 128 ? (g_bx_force != 0xffffffffu ? g_bx_force : 0) : u < 32 ? R.nvn_tex[s][u] : 0;
    RsMemo *rm = NULL;
    if (rm_nh && !D.has_ckpt && resmemo_on()) {
        rm = &g_rsm[((rm_nh * 0x9E3779B97F4A7C15ULL) >> 50) ^ (unsigned)v->smp[i].dim];
        if (rm->gen == R.gen && rm->nh == rm_nh && rm->dim == (int)v->smp[i].dim && rm->tp == R.tpool && rm->sp == R.spool && rm->vt->layout == rm->layout && !rm->t->alias_from && R.depth.tex != rm->t) {
            int at = 0;
            for (int k = 0; k < R.ncol; k++) at |= R.col[k].tex == rm->t;
            if (!at) { g_dtex[g_ndtex].view = rm->view; g_dtex[g_ndtex].smp = rm->smp; g_dtex[g_ndtex].layout = rm->layout; g_dtex[g_ndtex].id = rm->view_id; g_ndtex++; if (g_dprof > 0) { g_dprof_smp_hit++; g_res_hit_t += tk() - rt0; } return; }
        } else if (resmemo_xb() && rm->stamp && rm->nh == rm_nh && rm->dim == (int)v->smp[i].dim && rm->tp == R.tpool && rm->sp == R.spool && rm->t && rm->vt) {
            Tex *xt = NULL; View xv; SamplerParams xs;
            int xr = u >= 128 ? (g_bx_force != 0xffffffffu ? nvn_front_handle(R.tpool, R.spool, g_bx_force, &xt, &xv, &xs) : 0)
                              : u < 32 ? nvn_front_handle(R.tpool, R.spool, R.nvn_tex[s][u], &xt, &xv, &xs) : 0;
            int at = xt && R.depth.tex == xt;
            for (int k = 0; xt && !at && k < R.ncol; k++) at |= R.col[k].tex == xt;
            if ((xr & 1) && xt == rm->t && !memcmp(&xv, &rm->pview, sizeof xv) && ((xr & 2) != 0) == rm->has_sp && (!rm->has_sp || !memcmp(&xs, &rm->spm, sizeof xs)) &&
                xt->vk == rm->vt && rm->vt->t == xt && !xt->alias_from && !xt->dirty && !xt->dec_pending && !at && xt->mem && xt->data_size) {
                int kept = 0;
                if (wwle_on()) kept = nvn_front_range_kept_le((uint64_t)(uintptr_t)xt->mem, xt->data_size, rm->stamp) == 1;
                else { const uint64_t now = nvn_front_range_keep((uint64_t)(uintptr_t)xt->mem, xt->data_size); kept = now && now <= rm->stamp; }
                if (kept) {
                    if (rm->vt->layout != rm->layout) vt_layout(rm->vt, rm->layout);   /* as the miss path: the stored layout is the sampled one (not attached, above) */
                    rm->gen = R.gen;
                    g_dtex[g_ndtex].view = rm->view; g_dtex[g_ndtex].smp = rm->smp; g_dtex[g_ndtex].layout = rm->layout; g_dtex[g_ndtex].id = rm->view_id; g_ndtex++;
                    if (g_dprof > 0) { g_dprof_smp_hit++; g_res_hit_t += tk() - rt0; g_res_xb_n++; g_res_xb_t += tk() - rt0; }
                    return;
                }
            }
        }
    }
    LONG64 ht0 = g_dprof > 0 ? tk() : 0;
    int r = u >= 128 ? (g_bx_force != 0xffffffffu ? nvn_front_handle(R.tpool, R.spool, g_bx_force, &t, &view, &sp) : 0)      /* TEX.B array slot (resolve_stage) */
          : u < 32 ? nvn_front_handle(R.tpool, R.spool, R.nvn_tex[s][u], &t, &view, &sp) : 0;
    if (g_dprof > 0) { g_res_handle_t += tk() - ht0; g_res_miss_n++; }
    DTexInfo *di = D.has_ckpt ? &g_dtex_info[g_ndtex] : NULL;      /* PR #32: for the device loss report, only with the markers on */
    if (di) { memset(di, 0, sizeof *di); di->dim = v->smp[i].dim; di->unit = (uint8_t)u; di->stage = (uint8_t)s; di->dummy = 1; }
    g_dtex[g_ndtex].view = g_dummy.v[v->smp[i].dim]; g_dtex[g_ndtex].smp = g_smp_default; g_dtex[g_ndtex].layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL; g_dtex[g_ndtex].id = 0; /* dummy views live until device shutdown */
    {   static int uil = -2; if (uil == -2) uil = getenv("SSBU_VK_UILOG") ? atoi(getenv("SSBU_VK_UILOG")) : -1;      /* TEST: what the window texture's draws sample */
        Tex *c0 = R.ncol ? R.col[0].tex : NULL;
        if (uil > 0 && g_battle_frames == uil && c0 && wintex_is(c0))
            printf("nvn_vk_windraw: stage %d sampler %d unit %u: handle %llx -> %d: %s %dx%d format 0x%x target %d%s rt_tick %lld alias_from %p\n", s, i, u, (unsigned long long)(u < 32 ? R.nvn_tex[s][u] : 0), r,
                   t ? "texture" : "none", t ? t->b.width : 0, t ? t->b.height : 0, t ? t->b.format : 0, t ? t->b.target : 0, t && t->dead ? " DEAD" : "", t ? t->rt_tick : 0, t ? (void *)t->alias_from : NULL);
    }
    if (r & 1) {
        if (t->alias_from && !t->dead) alias_refresh_vk(t, 0);
        LONG64 _mt = g_dprof > 0 ? tk() : 0;
        VTex *vt = vt_get(t);
        if (g_dprof > 0) g_res_vtget_t += tk() - _mt;
        EView e;
        int attached = R.depth.tex == t, dim = v->smp[i].dim;
        for (int k = 0; k < R.ncol; k++) attached |= R.col[k].tex == t;
        _mt = g_dprof > 0 ? tk() : 0;
        eview_of(t, vt, &view, &e);
        if (g_dprof > 0) g_res_eview_t += tk() - _mt;
        int have = target_dim(e.target);
        if (di) { di->fmt = (uint16_t)t->b.format; di->w = (uint16_t)t->b.width; di->h = (uint16_t)t->b.height; di->d = (uint16_t)t->b.depth; di->lv = (uint8_t)nvn_front_tex_levels(t); di->target = (uint8_t)e.target; }
        int ok = have == dim || (dim == DIM_2D && (have == DIM_2DA || have == DIM_CUBE || have == DIM_CUBEA)) || (dim == DIM_2DA && (have == DIM_2D || have == DIM_CUBE || have == DIM_CUBEA)) ||
                 (dim == DIM_CUBE && have == DIM_CUBEA) || (dim == DIM_CUBEA && have == DIM_CUBE) || (dim == DIM_1D && have == DIM_1DA) || (dim == DIM_1DA && have == DIM_1D) ||
                 ((dim == DIM_CUBE || dim == DIM_CUBEA) && (have == DIM_2DA) && e.nlay >= 6 && vt->w == vt->h);
        int blvl = bound_colour_level(t);          /* the level this texture is bound at as colour (-1: not bound): issue #41 */
        if (ok && vt->samples == 1 && attached && R.depth.tex == t && vt->aspect != VK_IMAGE_ASPECT_COLOR_BIT && !vt->is3d && have_targets_live() && depth_copy_on()) {
            /* 2026-12-25 (issues #29/#34): the copy is retaken only when it can be stale - a draw that CAN write the
             * depth or the stencil invalidates at the end of its own draw_prepare (the block after the resolve), so
             * this once-per-stale retake replaces the retake-before-every-such-draw that ended the pass dozens of
             * times a frame on the island (the write that staled the copy still costs the next reader a retake). */
            VTex *sh = depth_shadow(vt);              /* (AMD render bugs) the copy, not the bound image */
            { VView *vv = vt_view(sh, &e, dim, 0); g_dtex[g_ndtex].view = vv->view; g_dtex[g_ndtex].id = vv->id; } g_dtex[g_ndtex].layout = sh->layout; if (di) di->dummy = 0; if (g_dprof > 0) g_res_out_shadow++;
        } else if (ok && vt->samples == 1 && attached && vt->aspect == VK_IMAGE_ASPECT_COLOR_BIT && !vt->is3d && have_targets_live() && colour_copy_on() && blvl >= e.lvl0 && blvl < e.lvl0 + e.nlvl) {
            /* as the depth branch above (issue #41): a multi-target feedback draw that CAN write the colour target
             * stales the copy for the next reader at the end of this draw_prepare */
            VTex *sh = depth_shadow(vt);
            g_cc_used = 1;
            { VView *vv = vt_view(sh, &e, dim, 0); g_dtex[g_ndtex].view = vv->view; g_dtex[g_ndtex].id = vv->id; } g_dtex[g_ndtex].layout = sh->layout; if (di) di->dummy = 0; if (g_dprof > 0) g_res_out_shadow++;
        } else if (ok && vt->samples == 1) {
            if (g_dprof > 0) g_res_out_ok++;
            if (attached && have_targets_live()) { if (!vt->feedback) { vt->feedback = 1; R.feedback++; pass_end();
                    {   /* 2026-10-20 (render bugs V): the first feedback passes in the log: which shader samples which bound target */
                        static int nfb;
                        if (nfb++ < 24) printf("nvn_vk_fb: frame %lld, program #%d, %s unit %u samples a bound %s target (format 0x%x, %d x %d, view kind %d), depth test %d write %d, colour mask %x, targets %d\n",
                                               (long long)nvn_front_frame_next(), R.prog[s] ? R.prog[s]->serial : -1, s ? "fragment" : "vertex", u, R.depth.tex == t ? "DEPTH" : "COLOUR",
                                               t->b.format, t->b.width, t->b.height, dim, (int)(R.ds & 1), (int)((R.ds >> 1) & 1), (unsigned)R.chanmask, R.ncol);
                    } }
                _mt = g_dprof > 0 ? tk() : 0; vt_layout(vt, VK_IMAGE_LAYOUT_GENERAL); if (g_dprof > 0) g_res_layout_t += tk() - _mt; }
            else { _mt = g_dprof > 0 ? tk() : 0; vt_layout(vt, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); if (g_dprof > 0) g_res_layout_t += tk() - _mt; }
            _mt = g_dprof > 0 ? tk() : 0;
            { VView *vv = vt_view(vt, &e, dim, 0); g_dtex[g_ndtex].view = vv->view; g_dtex[g_ndtex].id = vv->id; } g_dtex[g_ndtex].layout = vt->layout; if (di) di->dummy = 0;
            if (g_dprof > 0) g_res_view_t += tk() - _mt;
            if (rm && !attached && !t->alias_from) {
                if (g_dprof > 0) g_res_out_store++;
                if (r & 2) { _mt = g_dprof > 0 ? tk() : 0; g_dtex[g_ndtex].smp = sampler_for(&sp, t, &view); if (g_dprof > 0) g_res_smp_t += tk() - _mt; }
                rm->nh = rm_nh; rm->tp = R.tpool; rm->sp = R.spool; rm->t = t; rm->vt = vt; rm->view = g_dtex[g_ndtex].view; rm->smp = g_dtex[g_ndtex].smp; rm->layout = vt->layout; rm->view_id = g_dtex[g_ndtex].id; rm->gen = R.gen; rm->dim = dim;
                rm->pview = view; rm->has_sp = (r & 2) != 0; if (r & 2) rm->spm = sp;
                {   /* after vt_get synced it: a later guest write stamps higher. keep==0 here (chunk not trusted yet) stores the
                     * global stamp counter instead: a write stamped after the fill (whenever its scan applies it) passes it at the
                     * validation, while the validation's own keep==0 (never watched) still misses. */
                    uint64_t k = resmemo_xb() && t->mem && t->data_size ? nvn_front_range_keep((uint64_t)(uintptr_t)t->mem, t->data_size) : 0;
                    rm->stamp = k ? k : resmemo_xb() && t->mem && t->data_size ? nvn_front_ww_stamp() : 0;
                }
                g_ndtex++;
                if (g_dprof > 0) g_res_miss_t += tk() - rt0;
                return;
            }
        } else { static int n; R.dummy_kind++; if (g_dprof > 0) g_res_out_dummy++;
            if (n < 3) printf("nvn_vk: (detail of the next line) frame %lld, program #%d, texture format 0x%x, %d x %d x %d, %d levels, draws so far with a dummy for a view-kind mismatch: %lld\n", (long long)nvn_front_frame_next(), R.prog[s] ? R.prog[s]->serial : -1, t->b.format, t->b.width, t->b.height, t->b.depth, nvn_front_tex_levels(t), (long long)R.dummy_kind);
            if (n++ < 20) printf("nvn_vk: texture unit %u of the %s stage: the shader declares view kind %d, the texture is kind %d (target %d, %d samples): a dummy is bound\n", u, s ? "fragment" : "vertex", dim, have, e.target, vt->samples); }
        if (r & 2) { LONG64 _mt2 = g_dprof > 0 ? tk() : 0; g_dtex[g_ndtex].smp = sampler_for(&sp, t, &view); if (g_dprof > 0) g_res_smp_t += tk() - _mt2; }
    }
    if (!(r & 1) && g_dprof > 0) g_res_out_none++;
    g_ndtex++;
    if (g_dprof > 0) g_res_miss_t += tk() - rt0;
}
static int have_targets_live(void);
/* Track O: a rectangle of the game's pixels (scissor, clear) on the scaled images of the pass: every image pixel the
 * rectangle touches (floor of the first edge, ceiling of the last). */
static void rs_rect(int *x, int *y, int *w, int *h) {
    int x0 = (int)floorf((float)*x * R.pass_sx), y0 = (int)floorf((float)*y * R.pass_sy);
    int x1 = (int)ceilf((float)(*x + *w) * R.pass_sx - 0.001f), y1 = (int)ceilf((float)(*y + *h) * R.pass_sy - 0.001f);
    *x = x0; *y = y0; *w = x1 > x0 ? x1 - x0 : 0; *h = y1 > y0 ? y1 - y0 : 0;
}
/* The dynamic state this command buffer holds now: a value set again unchanged is not sent (the game repeats its viewport,
 * depth and stencil state before most draws: ~25 driver calls a draw). g_dyn_ok = 0 at a new command buffer and after a
 * pipeline of our own with static state (draw_prepare: R.pipe_bound NULL), and under SSBU_VK_TEST. */
typedef struct { VkViewport vp; VkRect2D sc; float lw, db[3], bc[4]; uint32_t cm[2], wm[2], ref[2], cull, ff, dte, dwe, dco, ste, sop[2][4], dbe, rd; } DynVals;
static DynVals g_dyn_last;
static int g_dyn_ok, g_topo_last = -1;
#define DYN_SET(f, call) do { if (!g_dyn_ok || memcmp(&g_dyn_last.f, &v.f, sizeof v.f)) { call; } } while (0)
static void set_dynamic_state(void) {
    VkViewport vp;
    VkRect2D sc;
    DynVals v;
    uint64_t d = R.ds;
    memset(&v, 0, sizeof v);
    float x = R.have_viewport ? R.viewport[0] : 0, y = R.have_viewport ? R.viewport[1] : 0, w = R.have_viewport ? R.viewport[2] : (float)R.pass_w, h = R.have_viewport ? R.viewport[3] : (float)R.pass_h;
    if (R.pass_rs && R.have_viewport) { x *= R.pass_sx; w *= R.pass_sx; y *= R.pass_sy; h *= R.pass_sy; }      /* track O: the game's rectangle on the scaled image */
    vp.x = x; vp.y = y + h; vp.width = w; vp.height = -h; vp.minDepth = R.drange[0]; vp.maxDepth = R.drange[1];      /* NVN upper-left origin: clip y = +1 is row y (design, section 3) */
    if (vp.minDepth < 0) vp.minDepth = 0; if (vp.maxDepth > 1) vp.maxDepth = 1;
    v.vp = vp; DYN_SET(vp, vkCmdSetViewport(R.cmd, 0, 1, &vp));
    int sx = R.have_scissor ? R.scissor[0] : 0, sy = R.have_scissor ? R.scissor[1] : 0, sw = R.have_scissor ? R.scissor[2] : R.pass_w, sh = R.have_scissor ? R.scissor[3] : R.pass_h;
    if (R.pass_rs && R.have_scissor) rs_rect(&sx, &sy, &sw, &sh);
    if (sx < 0) { sw += sx; sx = 0; } if (sy < 0) { sh += sy; sy = 0; }
    if (sx > R.pass_w) sx = R.pass_w; if (sy > R.pass_h) sy = R.pass_h;
    if (sw > R.pass_w - sx) sw = R.pass_w - sx; if (sh > R.pass_h - sy) sh = R.pass_h - sy;
    sc.offset.x = sx; sc.offset.y = sy; sc.extent.width = (uint32_t)(sw > 0 ? sw : 0); sc.extent.height = (uint32_t)(sh > 0 ? sh : 0);
    v.sc = sc; DYN_SET(sc, vkCmdSetScissor(R.cmd, 0, 1, &sc));
    if (R.pass_rs && D.f2.features.wideLines) { float lw = R.line_width * R.pass_sx; v.lw = lw < V.props.limits.lineWidthRange[0] ? V.props.limits.lineWidthRange[0] : lw; } else
    v.lw = D.f2.features.wideLines ? R.line_width : 1.0f;
    DYN_SET(lw, vkCmdSetLineWidth(R.cmd, v.lw));
    v.db[0] = R.polyoff[1]; v.db[1] = D.f2.features.depthBiasClamp ? R.polyoff[2] : 0.0f; v.db[2] = R.polyoff[0];
    DYN_SET(db, vkCmdSetDepthBias(R.cmd, v.db[0], v.db[1], v.db[2]));
    memcpy(v.bc, R.blendc, sizeof v.bc); DYN_SET(bc, vkCmdSetBlendConstants(R.cmd, v.bc));
    v.cm[0] = (uint32_t)R.svmask[0]; v.cm[1] = (uint32_t)R.svmask[1];
    DYN_SET(cm, (vkCmdSetStencilCompareMask(R.cmd, VK_STENCIL_FACE_FRONT_BIT, v.cm[0]), vkCmdSetStencilCompareMask(R.cmd, VK_STENCIL_FACE_BACK_BIT, v.cm[1])));
    v.wm[0] = (uint32_t)R.swmask[0]; v.wm[1] = (uint32_t)R.swmask[1];
    DYN_SET(wm, (vkCmdSetStencilWriteMask(R.cmd, VK_STENCIL_FACE_FRONT_BIT, v.wm[0]), vkCmdSetStencilWriteMask(R.cmd, VK_STENCIL_FACE_BACK_BIT, v.wm[1])));
    v.ref[0] = (uint32_t)R.sref[0]; v.ref[1] = (uint32_t)R.sref[1];
    DYN_SET(ref, (vkCmdSetStencilReference(R.cmd, VK_STENCIL_FACE_FRONT_BIT, v.ref[0]), vkCmdSetStencilReference(R.cmd, VK_STENCIL_FACE_BACK_BIT, v.ref[1])));
    v.cull = R.poly[0] & 3; DYN_SET(cull, vkCmdSetCullMode(R.cmd, v.cull));
    v.ff = R.poly[1] ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE; DYN_SET(ff, vkCmdSetFrontFace(R.cmd, (VkFrontFace)v.ff));
    {   /* session 13, TEST ONLY (the missing stage pieces on zelda_temple): SSBU_VK_TEST bits: 1 no culling, 2 depth clamp always on, 4 no depth bias */
        static int tst = -1;
        if (tst < 0) tst = getenv("SSBU_VK_TEST") ? atoi(getenv("SSBU_VK_TEST")) : 0;
        if (tst & 1) vkCmdSetCullMode(R.cmd, VK_CULL_MODE_NONE);
        if (tst & 4) vkCmdSetDepthBias(R.cmd, 0, 0, 0);
        g_vk_test = tst;
    }
    v.dte = (uint32_t)(d & 1); v.dwe = (uint32_t)((d >> 1) & 1);
    DYN_SET(dte, vkCmdSetDepthTestEnable(R.cmd, v.dte)); DYN_SET(dwe, vkCmdSetDepthWriteEnable(R.cmd, v.dwe));
    { unsigned f = (unsigned)(d >> 4) & 15; VkCompareOp op = (VkCompareOp)(f >= 1 && f <= 8 ? f - 1 : 7);
      if ((g_vk_test & 32) && op == VK_COMPARE_OP_EQUAL) op = VK_COMPARE_OP_ALWAYS;      /* session 14, TEST: SSBU_VK_TEST bit 32: a depth test "equal" passes always (is the missing wall an equal-depth pass after a depth pre-pass?) */
      if ((g_vk_test & 128) && op == VK_COMPARE_OP_EQUAL) op = VK_COMPARE_OP_LESS_OR_EQUAL;      /* round 17, TEST: bit 128 / 256: "equal" becomes less-or-equal / greater-or-equal */
      if ((g_vk_test & 256) && op == VK_COMPARE_OP_EQUAL) op = VK_COMPARE_OP_GREATER_OR_EQUAL;
      if ((g_vk_test & 64) && (d & 1)) { static LONG64 n[8]; if (n[op & 7]++ == 0) printf("nvn_vk: TEST: depth compare op %d in use (0 never, 1 less, 2 equal, 3 less-or-equal, 4 greater, 5 not equal, 6 greater-or-equal, 7 always), depth write %d\n", (int)op, (int)((d >> 1) & 1)); }
      v.dco = (uint32_t)op; DYN_SET(dco, vkCmdSetDepthCompareOp(R.cmd, op)); }
    v.ste = (uint32_t)((d >> 2) & 1); DYN_SET(ste, vkCmdSetStencilTestEnable(R.cmd, v.ste));
    {   static const uint8_t op[9] = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_KEEP, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_INCREMENT_AND_CLAMP, VK_STENCIL_OP_DECREMENT_AND_CLAMP, VK_STENCIL_OP_INVERT,
                                      VK_STENCIL_OP_INCREMENT_AND_WRAP, VK_STENCIL_OP_DECREMENT_AND_WRAP};
#define SOP(sh) ((VkStencilOp)op[((d >> (sh)) & 15) < 9 ? ((d >> (sh)) & 15) : 1])
#define SFN(sh) ((VkCompareOp)((((d >> (sh)) & 15) >= 1 && ((d >> (sh)) & 15) <= 8) ? ((d >> (sh)) & 15) - 1 : 7))
        v.sop[0][0] = SOP(16); v.sop[0][1] = SOP(24); v.sop[0][2] = SOP(20); v.sop[0][3] = SFN(8);      /* (fail, pass, depth fail, compare); NVN order: stencil fail, depth fail, depth pass */
        v.sop[1][0] = SOP(28); v.sop[1][1] = SOP(36); v.sop[1][2] = SOP(32); v.sop[1][3] = SFN(12);
        DYN_SET(sop, (vkCmdSetStencilOp(R.cmd, VK_STENCIL_FACE_FRONT_BIT, (VkStencilOp)v.sop[0][0], (VkStencilOp)v.sop[0][1], (VkStencilOp)v.sop[0][2], (VkCompareOp)v.sop[0][3]),
                      vkCmdSetStencilOp(R.cmd, VK_STENCIL_FACE_BACK_BIT, (VkStencilOp)v.sop[1][0], (VkStencilOp)v.sop[1][1], (VkStencilOp)v.sop[1][2], (VkCompareOp)v.sop[1][3])));
#undef SOP
#undef SFN
    }
    v.dbe = (uint32_t)((R.poly[3] >> (R.poly[2] < 3 ? R.poly[2] : 2)) & 1);          /* offset enable bits: point, line, fill; the polygon mode picks one */
    DYN_SET(dbe, vkCmdSetDepthBiasEnable(R.cmd, v.dbe));
    v.rd = (uint32_t)R.rast_discard; DYN_SET(rd, vkCmdSetRasterizerDiscardEnable(R.cmd, v.rd));
    g_dyn_last = v; g_dyn_ok = !g_vk_test;          /* (a test override above is sent again every time) */
}
#undef DYN_SET
static int have_targets_live(void) { return R.in_pass || R.have_targets; }
/* Session 4: the state that left the pipeline key (VK_EXT_extended_dynamic_state3). Set after a pipeline is bound, whenever
 * one of the values changed, the pass changed, or a pipeline of our own (static state) was bound in between. Like
 * set_dynamic_state(), only the groups whose values changed are sent. */
typedef struct {
    VkBool32 en[8];
    VkColorBlendEquationEXT eq[8];
    VkColorComponentFlags wm[8];
    VkPolygonMode poly;
    VkBool32 a2c;
    int samples;
    VkSampleMask smask;
    VkBool32 dclamp;
} Dyn3Vals;
static Dyn3Vals g_dyn3_last;
static int g_dyn3_ok;
#define DYN3_SET(f, call) do { if (!g_dyn3_ok || memcmp(&g_dyn3_last.f, &v.f, sizeof v.f)) { call; } } while (0)
static void set_dynamic_state3(int samples) {
    Dyn3Vals v;
    uint32_t n = V.props.limits.maxColorAttachments < 8 ? V.props.limits.maxColorAttachments : 8;
    for (int i = 0; i < 8; i++) {
        const uint8_t *b = R.blend[i];
        v.en[i] = R.blend_on >> i & 1; v.wm[i] = (R.chanmask >> (i * 4)) & 15;
        v.eq[i].srcColorBlendFactor = blend_factor(b[0]); v.eq[i].dstColorBlendFactor = blend_factor(b[1]); v.eq[i].colorBlendOp = blend_op(b[4]);
        v.eq[i].srcAlphaBlendFactor = blend_factor(b[2]); v.eq[i].dstAlphaBlendFactor = blend_factor(b[3]); v.eq[i].alphaBlendOp = blend_op(b[5]);
    }
    DYN3_SET(en, vkCmdSetColorBlendEnableEXT(R.cmd, 0, n, v.en));
    DYN3_SET(eq, vkCmdSetColorBlendEquationEXT(R.cmd, 0, n, v.eq));
    DYN3_SET(wm, vkCmdSetColorWriteMaskEXT(R.cmd, 0, n, v.wm));
    v.poly = R.poly[2] == 0 ? VK_POLYGON_MODE_POINT : R.poly[2] == 1 ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
    DYN3_SET(poly, vkCmdSetPolygonModeEXT(R.cmd, v.poly));
    v.a2c = R.ms[1] != 0;
    DYN3_SET(a2c, vkCmdSetAlphaToCoverageEnableEXT(R.cmd, v.a2c));
    v.samples = samples ? samples : 1; v.smask = R.sample_mask;
    if (!g_dyn3_ok || g_dyn3_last.samples != v.samples || g_dyn3_last.smask != v.smask)
        vkCmdSetSampleMaskEXT(R.cmd, (VkSampleCountFlagBits)v.samples, &v.smask);
    v.dclamp = (VkBool32)(R.depth_clamp != 0 || (g_vk_test & 2));
    if (D.f2.features.depthClamp) DYN3_SET(dclamp, vkCmdSetDepthClampEnableEXT(R.cmd, v.dclamp));
    g_dyn3_last = v; g_dyn3_ok = !g_vk_test;      /* (a test override is sent again every time, as in set_dynamic_state) */
    R.dyn3_samples = samples;
}
#undef DYN3_SET

/* ---------------------------------------------------------------- compute (M3; design section 3, "DispatchCompute" and "Storage buffers written by compute")
 * A storage buffer a compute stage may write gets a Vulkan buffer of its own (CB: host-visible memory, filled from guest
 * memory at its first dispatch of the batch). Later commands of the SAME batch whose range lies inside it bind that buffer
 * (the fighter's vertex buffers: no round trip). At the end of the batch the command buffer is submitted and the CBs become
 * "pending"; when that submission has finished the ranges a dispatch REALLY wrote (mx_wm, one word per dispatch in the
 * stream ring) are copied back to guest memory (cb_land): at the latest before the next batch reads guest memory, earlier
 * when the render thread is idle or a sync is waited for. The OpenGL path copies back before the next draw; what guest
 * memory holds once the batch is done is the same. Anything that reads guest memory through a range that only partly lies
 * in a CB forces the copy-back at once (cb_sync: submit, wait; counted). */
typedef struct { uint64_t addr, size, cap, busy; VkBuffer buf; VMem mem; int state, dirty; uint8_t *snap; uint64_t snap_cap; int stale, age; uint64_t kserial, ww; VkBuffer stg; VMem stg_mem; uint64_t stg_cap, lserial; uint32_t wchk; uint8_t wrote, touch, mid_stg; uint8_t slow; uint64_t wserial; } CB;  /* state: 0 free, 1 live in this batch, 2 pending (batch submitted), 3 kept (SSBU_VK_CBKEEP); snap: guest memory as it was when the CB was filled; stale: the buffer holds what compute wrote and guest memory does not; kserial: the submission that ended the last batch that used it; wserial: the one with the last dispatch that may write it */
static int g_cb_merge = -1;                        /* SSBU_VK_CBMERGE=0: the whole range is copied back as before session 5 */
/* Round 16 (P3 section 15), SSBU_VK_CBKEEP=1 (0 = before: every buffer is filled from guest memory at its first dispatch of
 * a batch, twice, and merged back after the batch): a compute-written buffer STAYS on the GPU side between batches.
 * When the batch that used it has finished it becomes "kept": nothing is copied back. The next batch's dispatch into
 * the SAME range (address and size) takes the kept buffer as it is: no copy in either. Its bytes go back to guest memory
 * ("landing") only when something needs them there: a read of an overlapping range by a draw or a dispatch that is not
 * served by the buffer itself, a new compute buffer over a different extent, a command that reads or writes guest memory
 * (buffer copies, texel copies), or when two batches have passed without a dispatch into it. What a draw reads is the
 * same bytes as before as long as the GAME does not write the range itself between two dispatches (it would be
 * overwritten by the old copy-back as well, one batch later) and does not read compute's output from guest memory.
 * The game writing the range is not left to luck: the game's heap is write-watched (nvn_gl.c, ww_newest); before a
 * kept buffer is taken again the watch is asked, and when a page of the range was written by the CPU since the buffer
 * was filled, the buffer lands with the word-by-word merge of session 5 (a word the game changed stays the game's) and is
 * filled from guest memory again: what the old path did every batch, now only when there was a write (counted). Memory
 * that is not write-watched: no such check (counted as "unwatched").
 * SSBU_VK_CBKEEP=2 (test): the same, and the whole pages inside every kept range are made inaccessible; any access by
 * any thread is counted and logged ("nvn_vk_cbguard:": address, read or write, thread, host code address), the pages
 * are opened again and the access goes on. Counts in the "nvn_vk_cbkeep:" line every 600 frames.
 * SSBU_VK_CBMEM=1: the buffers are made in device-local host-visible memory (as SSBU_VK_BUFMEM does for the ring). */
#define VK_CBKEEP_DEFAULT 1                        /* since runs p16_s_* / p16_g_* / p16t_*: state hash identical on four stages, same-frame pictures identical on two, 0 trapped accesses */
static int g_cb_keep = -1, g_cb_nkept, g_cb_dl = -1;
static uint64_t g_kept_lo = ~0ull, g_kept_hi, g_live_lo = ~0ull, g_live_hi;      /* g_live_*: bounds of the buffers live in this batch (cb_inside / cb_overlap are not asked for a range outside them) */
static LONG64 g_ck_hits, g_ck_fills, g_ck_fill_bytes, g_ck_land[5], g_ck_land_bytes, g_ck_guard_fail, g_ck_unwatched, g_ck_gwords, g_ck_conflicts, g_ck_land_tk, g_ck_land_max;     /* landings by cause: 0 not dispatched into for two batches, 1 a read of an overlapping range, 2 a new compute buffer over another extent, 3 a guest-memory command, 4 the game wrote a page of the range */
uint64_t nvn_front_mem_newest(const void *p, size_t n);      /* nvn_gl.c */
static SRWLOCK g_cg_lock = SRWLOCK_INIT;
static struct { uintptr_t lo, hi; DWORD old; } g_cg[256];
static volatile LONG64 g_cg_reads, g_cg_writes, g_cg_render;
static uintptr_t g_cg_span_lo = ~(uintptr_t)0, g_cg_span_hi;
static DWORD g_cg_render_tid;
#ifdef _WIN32
static LONG CALLBACK cg_veh(EXCEPTION_POINTERS *x) {
    if (x->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || x->ExceptionRecord->NumberParameters < 2 || x->ExceptionRecord->ExceptionInformation[0] > 1) return EXCEPTION_CONTINUE_SEARCH;
    uintptr_t a = (uintptr_t)x->ExceptionRecord->ExceptionInformation[1];
    int wr = x->ExceptionRecord->ExceptionInformation[0] == 1;
    LONG res = EXCEPTION_CONTINUE_SEARCH;
    if (a < g_cg_span_lo || a >= g_cg_span_hi) return res;
    AcquireSRWLockExclusive(&g_cg_lock);
    for (int i = 0; i < 256; i++) {
        if (!g_cg[i].hi || a < g_cg[i].lo || a >= g_cg[i].hi) continue;
        DWORD old;
        VirtualProtect((void *)g_cg[i].lo, g_cg[i].hi - g_cg[i].lo, g_cg[i].old, &old);
        if (wr) InterlockedIncrement64(&g_cg_writes); else InterlockedIncrement64(&g_cg_reads);
        if (GetCurrentThreadId() == g_cg_render_tid) InterlockedIncrement64(&g_cg_render);
        { static volatile LONG n; if (InterlockedIncrement(&n) <= 60) printf("nvn_vk_cbguard: %s of %llx (kept compute range pages %llx..%llx) by thread %lu%s, host code %p\n", wr ? "WRITE" : "READ", (unsigned long long)a, (unsigned long long)g_cg[i].lo, (unsigned long long)g_cg[i].hi,
                                                                 (unsigned long)GetCurrentThreadId(), GetCurrentThreadId() == g_cg_render_tid ? " (the render thread)" : "", (void *)x->ExceptionRecord->ExceptionAddress); }
        g_cg[i].lo = g_cg[i].hi = 0;
        res = EXCEPTION_CONTINUE_EXECUTION;
        break;
    }
    if (res == EXCEPTION_CONTINUE_SEARCH) {       /* opened by the render thread between the fault and here */
        MEMORY_BASIC_INFORMATION mi;
        if (VirtualQuery((void *)a, &mi, sizeof mi) && mi.State == MEM_COMMIT && (mi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE))) res = EXCEPTION_CONTINUE_EXECUTION;
    }
    ReleaseSRWLockExclusive(&g_cg_lock);
    return res;
}
#endif
static int cb_keep_mode(void) {
    if (g_cb_keep < 0) {
        const char *e = getenv("SSBU_VK_CBKEEP");
        g_cb_keep = e ? atoi(e) : VK_CBKEEP_DEFAULT;
        if (getenv("SSBU_COMPUTE_CMP") && atoi(getenv("SSBU_COMPUTE_CMP"))) g_cb_keep = 0;      /* that comparison reads compute's output from guest memory after every batch */
#ifdef _WIN32
        if (g_cb_keep == 2) { AddVectoredExceptionHandler(1, cg_veh); printf("nvn_vk: SSBU_VK_CBKEEP=2: accesses to kept compute ranges are trapped and logged (test)\n"); }
#else
        if (g_cb_keep == 2) { g_cb_keep = 1; printf("nvn_vk: SSBU_VK_CBKEEP=2 (trapping accesses, a test) is not available in the Linux build: 1 is used\n"); }
#endif
        g_cg_render_tid = GetCurrentThreadId();
    }
    return g_cb_keep;
}
static void cg_guard(int i, uint64_t addr, uint64_t size) {
    uintptr_t lo = ((uintptr_t)addr + 4095) & ~(uintptr_t)4095, hi = (uintptr_t)(addr + size) & ~(uintptr_t)4095;
    if (hi <= lo) return;
    AcquireSRWLockExclusive(&g_cg_lock);
    if (!g_cg[i].hi) {
        DWORD old = 0;
        if (lo < g_cg_span_lo) g_cg_span_lo = lo;
        if (hi > g_cg_span_hi) g_cg_span_hi = hi;
        if (VirtualProtect((void *)lo, hi - lo, PAGE_NOACCESS, &old)) { g_cg[i].lo = lo; g_cg[i].hi = hi; g_cg[i].old = old; } else g_ck_guard_fail++;
    }
    ReleaseSRWLockExclusive(&g_cg_lock);
}
static void cg_unguard(int i) {
    if (g_cb_keep != 2) return;
    AcquireSRWLockExclusive(&g_cg_lock);
    if (g_cg[i].hi) { DWORD old; VirtualProtect((void *)g_cg[i].lo, g_cg[i].hi - g_cg[i].lo, g_cg[i].old, &old); g_cg[i].lo = g_cg[i].hi = 0; }
    ReleaseSRWLockExclusive(&g_cg_lock);
}
typedef struct { uint64_t wm_off; uint32_t written; int16_t cb[16]; } CDisp;
static CB g_cb[256];
static CDisp g_cdisp[2048];
static int g_ncdisp, g_cb_live, g_cb_pending, g_cb_cached = -1;
static uint64_t g_cb_serial;                       /* the submission the pending CBs wait for */
/* SSBU_VK_CBKEEP: the buffer's bytes go to guest memory. With the snapshot of the fill (SSBU_VK_CBMERGE, the default) only
 * the words compute changed since the fill are written, and a word the game changed since then stays the game's. */
static void cb_keep_back(CB *c, const uint8_t *src) {      /* src: the bytes in ordinary memory already (the copy of an asynchronous landing), or NULL = the buffer itself */
    if (!c->dirty && !c->stale) return;
#ifdef R1_MARK
    { void r1_wrote(uint64_t, uint64_t); r1_wrote(c->addr, c->size); }      /* R1 (r1_state.c): compute results written back into guest memory are marked */
#endif
    nvn_front_ww_note(c->addr, c->size);
    if (!c->snap) memcpy(P(c->addr), src ? src : (const uint8_t *)c->mem.map, (size_t)c->size);
    else if (src) {
        uint64_t *g = P(c->addr);
        const uint64_t *s = (const uint64_t *)c->snap, *m = (const uint64_t *)src;
        size_t nw = (size_t)(c->size / 8), tail = (size_t)(c->size & 7);
        for (size_t k = 0; k < nw; k++) {
            uint64_t sv = s[k], mv = m[k];
            if (mv == sv) { if (g[k] != sv) g_ck_gwords++; continue; }
            if (g[k] == sv) g[k] = mv; else { g_ck_gwords++; g_ck_conflicts++; }
        }
        if (tail) memcpy((uint8_t *)g + nw * 8, (const uint8_t *)m + nw * 8, tail);
    } else {
        /* the buffer may be write-combined device memory (SSBU_VK_CBMEM): read word by word it costs about 1 us per word
         * (run p16t_bf_after: 12.8 ms of the render thread for one landing); it is read ONCE, in one block, into ordinary
         * memory, and compared there */
        static uint8_t *tmp; static uint64_t tmp_cap;
        if (tmp_cap < c->size) { free(tmp); tmp_cap = (c->size + 65535) & ~(uint64_t)65535; tmp = malloc((size_t)tmp_cap); }
        memcpy(tmp, c->mem.map, (size_t)c->size);
        uint64_t *g = P(c->addr);
        const uint64_t *s = (const uint64_t *)c->snap, *m = (const uint64_t *)tmp;
        size_t nw = (size_t)(c->size / 8), tail = (size_t)(c->size & 7);
        for (size_t k = 0; k < nw; k++) {
            uint64_t sv = s[k], mv = m[k];
            if (mv == sv) { if (g[k] != sv) g_ck_gwords++; continue; }
            if (g[k] == sv) g[k] = mv; else { g_ck_gwords++; g_ck_conflicts++; }
        }
        if (tail) memcpy((uint8_t *)g + nw * 8, (const uint8_t *)m + nw * 8, tail);
    }
    R.cb_bytes += (LONG64)c->size; g_ck_land_bytes += (LONG64)c->size;
}
static void cb_masks(void) {                       /* every recorded dispatch has run: which buffers did each one write? */
    for (int i = 0; i < g_ncdisp; i++) {
        uint32_t wm;
        memcpy(&wm, (uint8_t *)R.ring_mem.map + g_cdisp[i].wm_off, 4);
        wm &= g_cdisp[i].written;
        for (int k = 0; k < 16; k++) if ((wm >> k & 1) && g_cdisp[i].cb[k] >= 0) g_cb[g_cdisp[i].cb[k]].dirty = 1;
    }
    g_ncdisp = 0;
}
static uint32_t g_cb_epoch;
static uint32_t g_cb_landver;   /* bumped when a kept buffer leaves state 3/4 (lands, starts landing, dropped): validates buf_ref's kept-neg cache (SSBU_VK_CBNEG) */
/* The live compute buffers (state 1) in index order. cb_inside and cb_overlap used to walk every entry below g_cb_hi for
 * each buffer a draw names (the walk's own note below: 2.5 million entries a frame with four players, 1.9 ms of the render
 * thread); the live entries alone answer the same question, and in the same index order. The list is cleared when the batch
 * ends (cb_batch_end, cb_land) and kept ordered by insertion. SSBU_VK_LIVEIDX=0: the walk as before (A/B control). */
static int g_live_idx[256], g_live_n;
static uint32_t g_live_ver = 1;                    /* bumped whenever the live set changes (add or clear): validates the cb_inside/cb_overlap caches below */
static int g_liveidx = -1;
static int cb_liveidx_on(void) { if (g_liveidx < 0) g_liveidx = !(getenv("SSBU_VK_LIVEIDX") && !atoi(getenv("SSBU_VK_LIVEIDX"))); return g_liveidx; }
static void cb_live_add(int i) {
    g_live_ver++;
    if (!cb_liveidx_on() || g_live_n >= 256) return;
    int k = g_live_n;
    while (k > 0 && g_live_idx[k - 1] > i) { g_live_idx[k] = g_live_idx[k - 1]; k--; }
    g_live_idx[k] = i; g_live_n++;
}
static LONG64 g_dprof_cbq, g_dprof_cbit, g_dprof_cbold;      /* SSBU_VK_DRAWPROF: cb_inside/cb_overlap queries, entries walked, entries the old walk would have looked at */
/* midbatch: the command being prepared may still name a freed CB's buffer (it is recorded into the next submission), so
 * that buffer is not given out again before that submission has finished. */
static void cb_land(int midbatch) {                /* the GPU has finished everything that wrote a CB */
    LONG64 t0 = tk();
    cb_masks();
    for (int i = 0; i < 256; i++) {
        CB *c = &g_cb[i];
        if (!c->state || c->state >= 3) continue;
        if (g_cb_keep > 0 && c->state == 2) {      /* SSBU_VK_CBKEEP: the batch is over: the buffer stays, nothing is copied */
            c->stale |= c->dirty; c->dirty = 0; c->state = 3; c->age = 0; g_cb_nkept++;
            if (c->addr < g_kept_lo) g_kept_lo = c->addr;
            if (c->addr + c->size > g_kept_hi) g_kept_hi = c->addr + c->size;
            if (g_cb_keep == 2) cg_guard(i, c->addr, c->size);
            continue;
        }
#ifdef R1_MARK
        if (g_cb_keep <= 0 && c->dirty) { void r1_wrote(uint64_t, uint64_t); r1_wrote(c->addr, c->size); }      /* R1 (r1_state.c): the copy-back below is marked */
#endif
        if (g_cb_keep > 0) { cg_unguard(i); cb_keep_back(c, c->mid_stg ? (const uint8_t *)c->stg_mem.map : NULL); c->stale = 0; }      /* mid_stg: cb_sync had the GPU copy it into ordinary memory (V 2026-10-21) */
        else if (c->dirty && !c->snap) { nvn_front_ww_note(c->addr, c->size); memcpy(P(c->addr), c->mem.map, (size_t)c->size); R.cb_bytes += (LONG64)c->size; }
        else if (c->dirty) {
            /* Session 5: the copy-back is DEFERRED (up to the next batch), so the guest may have written into the range since
             * the CB was filled. Only what compute changed goes back: a word the guest changed meanwhile (guest != snapshot)
             * is kept and counted; when compute changed that word too it is a real conflict (counted apart; the guest's later
             * write stays, as on the OpenGL path where the copy-back comes before it). */
            uint64_t *g = P(c->addr);
            const uint64_t *s = (const uint64_t *)c->snap, *m = (const uint64_t *)c->mem.map;
            size_t nw = (size_t)(c->size / 8), tail = (size_t)(c->size & 7);
            LONG64 gw = 0, cf = 0;
            for (size_t k = 0; k < nw; k++) {
                uint64_t sv = s[k], mv = m[k];
                if (mv == sv) { if (g[k] != sv) gw++; continue; }
                if (g[k] == sv) g[k] = mv; else { gw++; cf++; }
            }
            if (tail) memcpy((uint8_t *)g + nw * 8, (const uint8_t *)m + nw * 8, tail);
            R.cb_bytes += (LONG64)c->size; R.cb_guest_words += gw; R.cb_conflict_words += cf;
            if (gw) { static int n; if (n++ < 10) printf("nvn_vk: copy-back of %llx+%llu: the guest wrote %lld words of the range while it was pending (%lld of them also written by compute); merged\n", (unsigned long long)c->addr, (unsigned long long)c->size, (long long)gw, (long long)cf); }
        }
        c->state = c->dirty = 0; c->mid_stg = 0;
        c->busy = midbatch ? R.serial + 1 : 0;
    }
    g_cb_live = g_cb_pending = 0; g_live_lo = ~0ull; g_live_hi = 0; g_live_n = 0; g_live_ver++;
    nvn_front_ccmp_landed();                       /* SSBU_COMPUTE_CMP: what the dispatches wrote is in guest memory now */
    g_cb_epoch++;
    g_tm[1] += tk() - t0;
    R.gen++;                                       /* guest memory changed: ranges are streamed again */
}
static void cb_ring_wrap(void) { if (g_cb_pending) cb_land(0); else cb_masks(); }      /* after cmd_wait_all: the mask words in the ring are about to be reused */
/* SSBU_VK_CBKEEP: a kept buffer's bytes go to guest memory and the entry is free (see the comment at g_cb_keep). The batch
 * that used it last has finished (it became "kept" only then); its Vulkan buffer is not given out again before the
 * submission that ended that batch has finished (busy). */
static void cb_kept_land(CB *c, int cause) {
    LONG64 t0 = tk();
    if (R.done < c->kserial) {                     /* kept before its submission had finished (cb_batch_start): it has now */
        if (R.recording && c->kserial > R.serial) cmd_submit(NULL, NULL);
        for (int i = 0; i < NSLOT; i++) if (R.slot[i].pending && R.slot[i].serial <= c->kserial) slot_wait(&R.slot[i]);
        if (R.done < c->kserial) R.done = c->kserial;
    }
    cg_unguard((int)(c - g_cb));
    cb_keep_back(c, NULL);
    c->state = 0; c->stale = c->dirty = 0; c->busy = c->touch ? R.serial + 2 : c->kserial; c->touch = 0; g_cb_landver++;      /* touch: a draw of this batch names the buffer (buf_ref): it may be in the command buffer after the one being recorded */
    g_ck_land[cause]++;
    if (--g_cb_nkept == 0) { g_kept_lo = ~0ull; g_kept_hi = 0; }
    R.gen++;                                       /* guest memory changed */
    { LONG64 dt = tk() - t0; g_tm[1] += dt; g_ck_land_tk += dt; if (dt > g_ck_land_max) g_ck_land_max = dt; }
}
/* Round 16, SSBU_VK_CBASYNC (default 1; 0 = every landing reads the buffer itself): a kept buffer that was not dispatched
 * into for two batches lands WITHOUT the CPU reading device memory (write-combined: 19-20 ms for the largest buffer,
 * runs p16t_bf_d / ica_d): the GPU copies it into a buffer in ordinary host memory (state 4, "landing"), and when that
 * submission has finished the bytes are merged into guest memory from there. Until then the entry counts as kept: a
 * read of an overlapping range, a new compute buffer over it or a guest-memory command first makes the copy finish
 * (submit if it is still being recorded, wait) and lands it: what guest memory holds when anything looks is the same. */
static int g_cb_async = -1;
static LONG64 g_ck_async, g_ck_async_forced, g_ck_dropped, g_ck_drawn;
static uint32_t g_cb_batch = 1;                    /* counts batches (vk_submit) */
static void cb_stg_ensure(CB *c) {               /* the buffer in ordinary (cached) memory a GPU copy of the CB lands in */
    if (c->stg_cap < c->size) {
        if (c->stg) { vkDestroyBuffer(V.device, c->stg, NULL); vmem_free(c->stg_mem); c->stg = NULL; }      /* only ever named by a landing that has finished */
        VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        VkMemoryRequirements rq;
        c->stg_cap = (c->size + 4095) & ~(uint64_t)4095;
        bi.size = c->stg_cap; bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VKC(vkCreateBuffer(V.device, &bi, NULL, &c->stg));
        vkGetBufferMemoryRequirements(V.device, c->stg, &rq);
        VkFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
        int found = 0;
        for (uint32_t i = 0; i < D.mp.memoryTypeCount; i++) if ((rq.memoryTypeBits >> i & 1) && (D.mp.memoryTypes[i].propertyFlags & want) == want) found = 1;
        if (!found) want &= ~(VkFlags)VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
        c->stg_mem = vmem_alloc(rq, want, 2);
        VKC(vkBindBufferMemory(V.device, c->stg, c->stg_mem.mem, c->stg_mem.off));
    }
}
static void cb_land_start(CB *c) {
    cb_stg_ensure(c);
    pass_end(); cmd_begin();
    VkBufferCopy r = {0, 0, c->size};
    vkCmdCopyBuffer(R.cmd, c->buf, c->stg, 1, &r);
    c->state = 4; c->lserial = R.serial + 1; g_cb_landver++;       /* the number the command buffer being recorded gets at its submission */
    g_ck_async++;
}
static void cb_land_finish(CB *c) {                /* state 4 and its copy has finished */
    LONG64 t0 = tk();
    cg_unguard((int)(c - g_cb));
    cb_keep_back(c, (const uint8_t *)c->stg_mem.map);
    c->state = 0; c->stale = c->dirty = 0; c->busy = c->lserial > c->kserial ? c->lserial : c->kserial; g_cb_landver++;
    if (--g_cb_nkept == 0) { g_kept_lo = ~0ull; g_kept_hi = 0; }
    R.gen++;
    { LONG64 dt = tk() - t0; g_tm[1] += dt; g_ck_land_tk += dt; if (dt > g_ck_land_max) g_ck_land_max = dt; }
}
static void cb_land_force(CB *c, int cause) {      /* the bytes are needed in guest memory now */
    if (R.recording && c->lserial > R.serial) cmd_submit(NULL, NULL);
    if (R.done < c->lserial) {
        for (int i = 0; i < NSLOT; i++) if (R.slot[i].pending && R.slot[i].serial <= c->lserial) slot_wait(&R.slot[i]);
        if (R.done < c->lserial) R.done = c->lserial;
    }
    g_ck_async_forced++; g_ck_land[cause]++;
    cb_land_finish(c);
}
static void cb_landing_poll(void) {                /* at the start of a batch: landings whose copy has finished; never waits */
    int open = 0;
    for (int i = 0; i < 256; i++) if (g_cb[i].state == 4 && R.done < g_cb[i].lserial) open = 1;
    if (open) for (int i = 0; i < NSLOT; i++) if (R.slot[i].pending && vkGetFenceStatus(V.device, R.slot[i].fence) == VK_SUCCESS) slot_wait(&R.slot[i]);
    for (int i = 0; i < 256; i++) if (g_cb[i].state == 4 && R.done >= g_cb[i].lserial) cb_land_finish(&g_cb[i]);
}
/* The kept and landing buffers as they are at the START of the batch (cb_kept_index, from vk_submit): during a batch the
 * set only shrinks (a buffer becomes kept only when a batch has finished), so a walk over this list sees every one. With
 * a landing in flight the count stays above zero for the whole batch, and every range a draw names was compared with
 * all 256 entries (runs p16_e_bfe / p16t_bf_g: draw preparation 4.1 -> 5.5-6.5 ms); now with the few of the list, inside
 * bounds that are exact at the start of the batch. */
static int16_t g_kept_idx[256];
static int g_kept_n;
static uint8_t g_kept_member[256];        /* slots in the frozen index above: cb_new reusing one at a new address unindexes it first (cb_kept_unindex), so the index stays sorted */
static uint32_t g_kept_epoch;             /* g_cb_epoch at the freeze: a mid-batch cb_land (epoch bump) may have kept buffers the index does not list */
static uint64_t g_kept_reach[256];   /* SSBU_VK_CBKEPTIDX (default on): g_kept_idx sorted by addr (cb_kept_index, once a batch); reach[n] = furthest end among entries 0..n, so buf_ref's scan (nvn_vk_draw.c buf_ref_inner) binary-searches instead of walking the whole list (~250 iterations a draw on the island). SSBU_VK_CBKEPTIDX=0: index order, linear scan, as before. */
static int keptidx_on(void) { static int on = -1; if (on < 0) on = !(getenv("SSBU_VK_CBKEPTIDX") && !atoi(getenv("SSBU_VK_CBKEPTIDX"))); return on; }
static int kept_addr_cmp(const void *a, const void *b) { uint64_t x = g_cb[*(const int16_t *)a].addr, y = g_cb[*(const int16_t *)b].addr; return x < y ? -1 : x > y; }
static void cb_kept_index(void) {
    g_kept_n = 0; g_kept_lo = ~0ull; g_kept_hi = 0;
    g_kept_epoch = g_cb_epoch; memset(g_kept_member, 0, sizeof g_kept_member);
    if (!g_cb_nkept) return;
    for (int i = 0; i < 256; i++) {
        if (g_cb[i].state < 3) continue;
        g_kept_member[i] = 1;
        g_kept_idx[g_kept_n++] = (int16_t)i;
        if (g_cb[i].addr < g_kept_lo) g_kept_lo = g_cb[i].addr;
        if (g_cb[i].addr + g_cb[i].size > g_kept_hi) g_kept_hi = g_cb[i].addr + g_cb[i].size;
    }
    if (keptidx_on()) {
        if (g_kept_n > 1) qsort(g_kept_idx, (size_t)g_kept_n, sizeof g_kept_idx[0], kept_addr_cmp);
        uint64_t reach = 0;
        for (int n = 0; n < g_kept_n; n++) { uint64_t e = g_cb[g_kept_idx[n]].addr + g_cb[g_kept_idx[n]].size; if (e > reach) reach = e; g_kept_reach[n] = reach; }
    }
}
/* cb_new is about to give a frozen-index slot a new address (it landed mid-batch first): take it out of the index
 * (and rebuild the reach suffix) so the order the binary searches rely on stays sorted. The slot's new buffer is
 * live, which the live walk sees; the index only ever shrinks during a batch. Rare (once per reused slot a batch),
 * and cb_new's own victim search already walks all 256 slots. */
static void cb_kept_unindex(int slot) {
    if (!g_kept_member[slot]) return;
    g_kept_member[slot] = 0;
    int pos = -1;
    for (int m = 0; m < g_kept_n; m++) if (g_kept_idx[m] == slot) { pos = m; break; }
    if (pos < 0) return;
    for (int m = pos; m + 1 < g_kept_n; m++) g_kept_idx[m] = g_kept_idx[m + 1];
    g_kept_n--;
    uint64_t reach = pos ? g_kept_reach[pos - 1] : 0;
    for (int m = pos; m < g_kept_n; m++) {
        uint64_t e = g_cb[g_kept_idx[m]].addr + g_cb[g_kept_idx[m]].size;
        if (e > reach) reach = e;
        g_kept_reach[m] = reach;
    }
}
static void cb_kept_range(uint64_t addr, uint64_t size, int cause) {
    if (!g_cb_nkept || addr >= g_kept_hi || addr + size <= g_kept_lo) return;
    /* SSBU_VK_CBKEPTRANGE (default on; needs the sorted index, SSBU_VK_CBKEPTIDX): only entries starting before
     * addr+size can overlap, and the reach prefix (furthest end up to each entry) ends the walk when nothing earlier
     * reaches addr either. The landed set is the same; the order becomes address order instead of slot order (each
     * landing is independent). SSBU_VK_CBKEPTRANGE=0: the linear walk over the whole list, as before. */
    static int krange_on = -1;
    if (krange_on < 0) krange_on = !(getenv("SSBU_VK_CBKEPTRANGE") && !atoi(getenv("SSBU_VK_CBKEPTRANGE")));
    if (krange_on && keptidx_on()) {
        int lo = 0, hi = g_kept_n;
        while (lo < hi) { int mid = (lo + hi) >> 1; if (g_cb[g_kept_idx[mid]].addr < addr + size) lo = mid + 1; else hi = mid; }
        for (int n = lo - 1; n >= 0 && g_kept_reach[n] > addr && g_cb_nkept; n--) {
            int i = g_kept_idx[n];
            if (g_cb[i].state < 3 || !(addr < g_cb[i].addr + g_cb[i].size && g_cb[i].addr < addr + size)) continue;
            if (g_cb[i].state == 3) cb_kept_land(&g_cb[i], cause); else cb_land_force(&g_cb[i], cause);
        }
        return;
    }
    for (int n = 0; n < g_kept_n && g_cb_nkept; n++) {
        int i = g_kept_idx[n];
        if (g_cb[i].state < 3 || !(addr < g_cb[i].addr + g_cb[i].size && g_cb[i].addr < addr + size)) continue;
        if (g_cb[i].state == 3) cb_kept_land(&g_cb[i], cause); else cb_land_force(&g_cb[i], cause);
    }
}
/* SSBU_VK_CBKEEP, the write check (SSBU_VK_CBWW=0: off). The whole pages inside the range are asked of the write watch
 * (a stamp newer than the one of the fill = the CPU wrote one of them); the bytes of the range on its first and last,
 * shared, page are compared with the snapshot of the fill (guest memory there is untouched by us since the fill). */
static int g_cb_ww = -1;
static uint64_t cb_ww_query(CB *k) {
    uintptr_t a = (uintptr_t)k->addr, e = a + (uintptr_t)k->size, lo = (a + 4095) & ~(uintptr_t)4095, hi = e & ~(uintptr_t)4095;
    if (g_cb_merge <= 0) return nvn_front_mem_newest((void *)a, (size_t)k->size);
    return hi > lo ? nvn_front_mem_newest((void *)lo, hi - lo) : 1;
}
static int cb_guest_wrote(CB *k) {
    uintptr_t a = (uintptr_t)k->addr, e = a + (uintptr_t)k->size, lo = (a + 4095) & ~(uintptr_t)4095, hi = e & ~(uintptr_t)4095;
    if (k->snap) {
        if (hi <= lo) return memcmp((void *)a, k->snap, (size_t)k->size) != 0;
        if (lo > a && memcmp((void *)a, k->snap, lo - a)) return 1;
        if (e > hi && memcmp((void *)hi, k->snap + (hi - a), e - hi)) return 1;
    }
    uint64_t nw = cb_ww_query(k);
    if (!nw) { g_ck_unwatched++; return 0; }
    return nw > k->ww;
}
static void cb_kept_all(int cause) { for (int i = 0; i < 256 && g_cb_nkept; i++) { if (g_cb[i].state == 3) cb_kept_land(&g_cb[i], cause); else if (g_cb[i].state == 4) cb_land_force(&g_cb[i], cause); } }
/* The GPU copy is for buffers in write-combined device memory, where a CPU read is slow. Elsewhere (no large mapped video
 * memory: they are in cached host memory) it only cost: 220,261 of 220,369 copies were needed in the very batch that recorded
 * them (the next dispatch fills a range over them), a submission and a wait for the GPU in each frame (2027-01-02). Those are
 * read directly. SSBU_VK_CBASYNC=2: in-run A/B, the GPU copy for every buffer in the odd 300-frame windows, 3: always. */
static int cb_async_on(void) { return g_cb_async != 0; }
static void cb_kept_age(void) {                    /* at the start of a batch */
    static int lim = -1;
    if (lim < 0) lim = getenv("SSBU_VK_CBAGE") && atoi(getenv("SSBU_VK_CBAGE")) > 0 ? atoi(getenv("SSBU_VK_CBAGE")) : 2;      /* batches a kept buffer may stay without a dispatch into it */
    if (g_cb_async < 0) g_cb_async = getenv("SSBU_VK_CBASYNC") ? atoi(getenv("SSBU_VK_CBASYNC")) : 1;
    const int copy_all = g_cb_async == 3 || (g_cb_async == 2 && ((nvn_front_frame_next() / 300) & 1));
    cb_landing_poll();
    for (int i = 0; i < 256 && g_cb_nkept; i++) {
        CB *c = &g_cb[i];
        if (c->state == 3 && c->touch) { c->touch = 0; c->age = 0; c->kserial = R.serial + 1; continue; }      /* drawn from in the last batch: every command of that batch is in a submission up to this number */
        if (c->state != 3 || ++c->age <= lim) continue;
        if (!c->stale) {                           /* compute never wrote it: guest memory holds the same bytes: nothing to copy */
            cg_unguard(i);
            c->state = 0; c->dirty = 0; c->busy = c->kserial; g_ck_dropped++; g_cb_landver++;
            if (--g_cb_nkept == 0) { g_kept_lo = ~0ull; g_kept_hi = 0; }
        } else if (cb_async_on() && (c->slow || copy_all)) { g_ck_land[0]++; cb_land_start(c); }
        else if (c->slow || !cb_async_on() || R.done >= c->kserial) cb_kept_land(c, 0);      /* (not finished yet: at a later batch) */
    }
}
static void cb_poll(void) {                        /* pending CBs whose submission has finished are copied back; never waits */
    if (!g_cb_pending) return;
    if (R.done < g_cb_serial) for (int i = 0; i < NSLOT; i++) if (R.slot[i].pending && vkGetFenceStatus(V.device, R.slot[i].fence) == VK_SUCCESS) slot_wait(&R.slot[i]);
    if (R.done >= g_cb_serial) cb_land(0);
}
/* V 2026-10-21 (plan/phases/V_fps_collapse_2026-10-20.md): the owner's online match went to 28 fps, then 2, as soon as
 * Pikachu was in it: no dispatch target was ever kept any more (0.0 taken, 4.5 filled from guest memory per frame, 2.9 MB)
 * and copy-back cost 21 ms per frame inside the draw preparation. That is cb_sync called while buffers of the batch are
 * live: every one lands at once (submit, wait, and with SSBU_VK_CBMEM the CPU reads write-combined device memory, about
 * 20 ms per MB) and is freed, so nothing is kept for the next batch, and the next batch does it again: a slow path that
 * holds as long as the content that causes it is on screen. Every such landing is now counted by its cause and the first
 * ones are logged with the range and the buffer; 30 frames in a row with one print "SLOW PATH" with the cause. */
static int g_cb_hi;                                /* defined with the searches below */
enum { CBW_READ, CBW_ALIGN, CBW_WRITE, CBW_GCMD, CBW_TEX, CBW_FULL, CBW_RETIRE, CBW_OTHER, CBW_N };
static const char *const g_cbw_name[CBW_N] = {
    "a draw or dispatch reads a range that overlaps a compute buffer of this batch without lying inside it",
    "a draw or dispatch reads a range inside a compute buffer of this batch at an offset its descriptor cannot take",
    "a dispatch writes a range that overlaps another compute buffer of this batch",
    "a guest-memory command (buffer copy / uniform update / buffer clear)",
    "a texture copy or texel read-back",
    "2048 dispatches in one batch",
    "memory the game gave back",
    "other"};
static int g_cbw = CBW_OTHER;
static uint64_t g_cbw_addr, g_cbw_size;
static LONG64 g_ck_mid[CBW_N], g_ck_mid_bytes, g_ck_mid_gpu, g_ck_asm, g_ck_asm_bytes;
static LONG64 g_mid_last_frame = -10, g_mid_run_start, g_mid_run_n;
static int g_mid_reported, g_mid_last_why;
static char g_mid_last_desc[256];
#define CB_WHY(w, a, n) (g_cbw = (w), g_cbw_addr = (uint64_t)(a), g_cbw_size = (uint64_t)(n))
static void cb_mid_note(int why) {                 /* cb_sync is about to land the buffers live in this batch */
    uint64_t bytes = 0; const CB *hit = NULL;
    for (int i = 0; i < g_cb_hi; i++) {
        const CB *c = &g_cb[i];
        if (c->state != 1) continue;
        bytes += c->size;
        if (!hit && g_cbw_size && g_cbw_addr < c->addr + c->size && c->addr < g_cbw_addr + g_cbw_size) hit = c;
    }
    g_ck_mid[why]++; g_ck_mid_bytes += (LONG64)bytes;
    if (hit) snprintf(g_mid_last_desc, sizeof g_mid_last_desc, "range %llx+%llu, compute buffer %llx+%llu", (unsigned long long)g_cbw_addr, (unsigned long long)g_cbw_size, (unsigned long long)hit->addr, (unsigned long long)hit->size);
    else if (g_cbw_size) snprintf(g_mid_last_desc, sizeof g_mid_last_desc, "range %llx+%llu", (unsigned long long)g_cbw_addr, (unsigned long long)g_cbw_size);
    else g_mid_last_desc[0] = 0;
    g_mid_last_why = why; g_cbw_size = 0;
    { static int n; if (n++ < 16) printf("nvn_vk_cbkeep: frame %lld: compute buffers landed INSIDE a batch (%d live, %llu KB): %s%s%s\n", (long long)g_cur_frame, g_cb_live, (unsigned long long)(bytes >> 10), g_cbw_name[why], g_mid_last_desc[0] ? ": " : "", g_mid_last_desc); }
    if (g_cur_frame != g_mid_last_frame) {
        if (g_cur_frame - g_mid_last_frame > 2) { g_mid_run_start = g_cur_frame; g_mid_run_n = 0; }
        g_mid_run_n++; g_mid_last_frame = g_cur_frame;
        if (g_mid_run_n == 30 && !g_mid_reported) {
            g_mid_reported = 1;
            printf("nvn_vk_cbkeep: SLOW PATH since frame %lld: compute buffers are landed inside the batch in 30 frames in a row, so none is kept between batches (each one filled from guest memory and copied back every frame); cause: %s%s%s\n",
                   (long long)g_mid_run_start, g_cbw_name[why], g_mid_last_desc[0] ? ": " : "", g_mid_last_desc);
        }
    }
}
static int g_cb_midcopy = -1;                      /* SSBU_VK_CBMIDCOPY=0: a landing inside a batch reads the buffer with the CPU as before */
static void cb_sync(void) {                        /* guest memory must hold what compute wrote, now */
    int mid = g_cb_live != 0, why = g_cbw;
    g_cbw = CBW_OTHER;
    if (!g_cb_live && !g_cb_pending) { g_cbw_size = 0; return; }
    if (g_cb_live) {
        cb_mid_note(why);
        if (g_cb_midcopy < 0) g_cb_midcopy = !(getenv("SSBU_VK_CBMIDCOPY") && !atoi(getenv("SSBU_VK_CBMIDCOPY")));
        if (g_cb_keep > 0 && g_cb_dl == 1 && g_cb_midcopy) {
            /* the buffers are in write-combined device memory: the GPU copies them into ordinary memory in the submission
             * waited for below, and cb_land merges from there (the CPU reading the buffer itself: ~20 ms per MB) */
            pass_end(); cmd_begin();
            VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            vkCmdPipelineBarrier(R.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
            for (int i = 0; i < g_cb_hi; i++) {
                CB *c = &g_cb[i];
                if (c->state != 1) continue;
                cb_stg_ensure(c);
                VkBufferCopy r = {0, 0, c->size};
                vkCmdCopyBuffer(R.cmd, c->buf, c->stg, 1, &r);
                c->mid_stg = 1; g_ck_mid_gpu++;
            }
            mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(R.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        }
        g_cb_serial = cmd_submit(NULL, NULL); R.cb_syncs++;
    }
    if (R.done < g_cb_serial) {
        LARGE_INTEGER t0, t1;
        QueryPerformanceCounter(&t0);
        for (int i = 0; i < NSLOT; i++) if (R.slot[i].pending && R.slot[i].serial <= g_cb_serial) slot_wait(&R.slot[i]);
        if (R.done < g_cb_serial) R.done = g_cb_serial;
        QueryPerformanceCounter(&t1);
        R.cb_waits++; R.cb_wait_ticks += t1.QuadPart - t0.QuadPart;
    }
    cb_land(mid);
}
/* The start of a batch (vk_submit). SSBU_VK_LAZYLAND (default 1, with SSBU_VK_CBKEEP): the last batch's buffers become kept
 * at once instead of after a wait for the GPU to finish that batch, which made the CPU and the GPU take turns (70-Mii island:
 * 13 ms a frame at the batch start). Which ones the dispatches really wrote is then not read (cb_masks needs the finished
 * submission): every one counts as written, and cb_kept_land waits for its submission before it reads the buffer. =0: cb_sync. */
static void cb_batch_start(void) {
    static int lazy = -1;
    if (lazy < 0) lazy = !(getenv("SSBU_VK_LAZYLAND") && !atoi(getenv("SSBU_VK_LAZYLAND")));
    if (!lazy || g_cb_keep <= 0 || g_cb_live || !g_cb_pending) { cb_sync(); return; }
    cb_poll();                                     /* already finished: exact, as before */
    if (!g_cb_pending) return;
    g_ncdisp = 0;                                  /* their write masks are not read */
    for (int i = 0; i < 256; i++) {
        CB *c = &g_cb[i];
        if (c->state != 2) continue;
        c->stale = 1; c->dirty = 0; c->state = 3; c->age = 0; g_cb_nkept++;
        if (c->addr < g_kept_lo) g_kept_lo = c->addr;
        if (c->addr + c->size > g_kept_hi) g_kept_hi = c->addr + c->size;
        if (g_cb_keep == 2) cg_guard(i, c->addr, c->size);
    }
    g_cb_pending = 0; g_live_lo = ~0ull; g_live_hi = 0;
    g_cb_epoch++;
    R.gen++;
}
/* PR #41 (v1Ta44): finalization runs in queue order, while the guest storage still exists. Drain every overlapping CB,
 * including state 4 (an asynchronous landing). Never use the per-batch kept index here: cb_sync can add entries to it
 * after that index was built. Unrelated kept buffers retain their GPU-side contents and their reuse opportunity. */
static int cb_in_range(const CB *c, const Range *r) {
    if (!c->size || !r->size) return 0;
    return c->addr >= r->addr ? c->addr - r->addr < r->size : r->addr - c->addr < c->size;
}
void nvn_vk_memory_retire(void *arg) {
    const Range *range = arg;
    for (int i = 0; i < 256; i++) {
        if (g_cb[i].state && g_cb[i].state <= 2 && cb_in_range(&g_cb[i], range)) { CB_WHY(CBW_RETIRE, range->addr, range->size); cb_sync(); break; }
    }
    for (int i = 0; i < 256; i++) {
        CB *c = &g_cb[i];
        if (c->state < 3 || !cb_in_range(c, range)) continue;
        if (c->state == 3) cb_kept_land(c, 3); else cb_land_force(c, 3);
    }
}
static void cb_batch_end(void) {
    if (!g_cb_live) return;
    g_cb_serial = cmd_submit(NULL, NULL);
    for (int i = 0; i < 256; i++) if (g_cb[i].state == 1) { g_cb[i].state = 2; g_cb[i].kserial = g_cb_serial; g_cb[i].touch = 0; }
    g_cb_pending = g_cb_live; g_cb_live = 0; g_live_lo = ~0ull; g_live_hi = 0; g_live_n = 0; g_live_ver++;
}
/* Round "four players" (P3): both searches are made for every buffer a draw names (about 2.5 million entries looked at per
 * frame with four fighters: 1.9 ms of the render thread). g_cb_hi = one past the highest entry cb_new has ever handed out
 * (it never goes down): entries above it have state 0, so stopping there finds exactly what the walk over all 256 found,
 * in the same order. SSBU_VK_CBSCAN=0 = the walk over all 256 as before. The live entries (state 1) are kept in index order
 * in g_live_idx: walking those alone finds the same first entry, without the entries that are not live (SSBU_VK_LIVEIDX=0:
 * the walk below, as before). */
static int g_cb_hi, g_cb_scan = -1, g_cb_bound = -1;
/* cb_inside/cb_overlap answers cache (256 direct-mapped slots each): a draw's buffers repeat across draws, and the walk
 * was ~150 entries a query. Exactness: an entry is used only at the live-set version it was filled at (g_live_ver, bumped
 * on every add/clear, so the first-match order and the set are the same), and a hit pointer is revalidated (still state 1
 * and still containing/overlapping), so a mutated entry falls back to the walk. A cached miss (c == NULL) is exact under
 * the same version: only an addition could turn it into a hit, and additions bump the version. */
typedef struct { uint64_t addr, size; uint32_t ver; CB *c; } CbCache;
static CbCache g_cbin[1024], g_cbov[1024];   /* direct-mapped: a larger table only reduces collisions (entries are version-checked) */
static unsigned cb_cache_slot(uint64_t addr, uint64_t size) { return (unsigned)(((addr >> 4) ^ (addr >> 13) ^ (size * 0x9E3779B1u)) & 1023); }
static CB *cb_inside(uint64_t addr, uint64_t size) {
    if (g_cb_scan && cb_liveidx_on()) {
        CbCache *e = &g_cbin[cb_cache_slot(addr, size)];
        if (e->ver == g_live_ver && e->addr == addr && e->size == size) {
            if (g_dprof > 0) g_dprof_cbq++;
            if (!e->c) return NULL;
            if (e->c->state == 1 && addr >= e->c->addr && addr + size <= e->c->addr + e->c->size) return e->c;
        }
        if (g_dprof > 0) g_dprof_cbq++;
        for (int k = 0; k < g_live_n; k++) {
            CB *c = &g_cb[g_live_idx[k]];
            if (g_dprof > 0) g_dprof_cbit++;
            if (c->state == 1 && addr >= c->addr && addr + size <= c->addr + c->size) { e->addr = addr; e->size = size; e->ver = g_live_ver; e->c = c; return c; }
        }
        e->addr = addr; e->size = size; e->ver = g_live_ver; e->c = NULL;
        if (g_dprof > 0) g_dprof_cbold += g_cb_hi;
        return NULL;
    }
    int n = g_cb_scan ? g_cb_hi : 256;
    for (int i = 0; i < n; i++) if (g_cb[i].state == 1 && addr >= g_cb[i].addr && addr + size <= g_cb[i].addr + g_cb[i].size) { if (g_dprof > 0) { g_dprof_cbq++; g_dprof_cbit += (LONG64)i + 1; g_dprof_cbold += n; } return &g_cb[i]; }
    if (g_dprof > 0) { g_dprof_cbq++; g_dprof_cbit += n; g_dprof_cbold += n; }
    return NULL;
}
static int cb_touches(uint64_t addr, uint64_t size) {     /* a live, pending or landing CB over the range: a guest-memory command there waits for it (cb_sync) */
    if (!g_cb_live && !g_cb_pending) return 0;
    int n = g_cb_scan ? g_cb_hi : 256;
    for (int i = 0; i < n; i++) if ((g_cb[i].state == 1 || g_cb[i].state == 2 || g_cb[i].state == 4) && addr < g_cb[i].addr + g_cb[i].size && g_cb[i].addr < addr + size) return 1;
    return 0;
}
/* Guest-thread hint for nvn_front_memory_invalidate (nvn_gl.c): does a compute buffer hold
 * writes to this range that the CPU is about to read (states 1/2/4, the cb_touches set, plus
 * kept state 3 only when dirty/stale, which an overlapping read must land)? An exact overlap scan, not the kept/live
 * bounds: those span whole pools and passed 11,670 of 16,424 calls in the 2026-12-15 smoke
 * that had no compute buffer over the range either. Render-thread state read without a lock,
 * like the OpenGL gate's gpu_written hint (the GL retire gate reads its read-back list the
 * same way): a 1 is safe -- the job rechecks on the render thread -- and a 0 can only race a
 * buffer created at this moment, which the game's fence before reading compute results orders. */
int nvn_vk_cb_hint(uint64_t addr, uint64_t size) {
    if (!addr || !size) return 0;
    uint64_t end = addr + size < addr ? ~0ull : addr + size;
    volatile CB *cb = g_cb;
    int n = g_cb_scan ? g_cb_hi : 256;              /* g_cb_scan is set on the render thread; a stale read only widens/narrows the scan by entries that are state 0 */
    for (int i = 0; i < n; i++) {
        int state = cb[i].state;
        if (!state || (state == 3 && !cb[i].dirty && !cb[i].stale)) continue;
        uint64_t a = cb[i].addr, s = cb[i].size;
        if (s && a < end && addr < a + s) return 1;
    }
    return 0;
}
static int cb_overlap(uint64_t addr, uint64_t size) {
    if (g_cb_scan && cb_liveidx_on()) {
        CbCache *e = &g_cbov[cb_cache_slot(addr, size)];
        if (e->ver == g_live_ver && e->addr == addr && e->size == size) {
            if (g_dprof > 0) g_dprof_cbq++;
            if (!e->c) return 0;
            if (e->c->state == 1 && addr < e->c->addr + e->c->size && e->c->addr < addr + size) return 1;
        }
        if (g_dprof > 0) g_dprof_cbq++;
        for (int k = 0; k < g_live_n; k++) {
            CB *c = &g_cb[g_live_idx[k]];
            if (g_dprof > 0) g_dprof_cbit++;
            if (c->state == 1 && addr < c->addr + c->size && c->addr < addr + size) { e->addr = addr; e->size = size; e->ver = g_live_ver; e->c = c; return 1; }
        }
        e->addr = addr; e->size = size; e->ver = g_live_ver; e->c = NULL;
        if (g_dprof > 0) g_dprof_cbold += g_cb_hi;
        return 0;
    }
    int n = g_cb_scan ? g_cb_hi : 256;
    for (int i = 0; i < n; i++) if (g_cb[i].state == 1 && addr < g_cb[i].addr + g_cb[i].size && g_cb[i].addr < addr + size) { if (g_dprof > 0) { g_dprof_cbq++; g_dprof_cbit += (LONG64)i + 1; g_dprof_cbold += n; } return 1; }
    if (g_dprof > 0) { g_dprof_cbq++; g_dprof_cbit += n; g_dprof_cbold += n; }
    return 0;
}
/* CPU-side commands that read or overwrite guest memory must first observe any compute
 * writes held in a Vulkan buffer. Match OpenGL's cbuf_flush_if: land only overlapping
 * kept ranges, and submit/wait only when a live or pending buffer overlaps. */
/* EARLY LANDING (2027-01-02). The game reads a small target back each frame (the picking texture), always last frame's copy of
 * two: finished long ago. nvnMemoryPoolInvalidateMappedRange still queued behind the replay of the frame being drawn and then
 * waited for the whole GPU; a compute result of the frame before (the shadow fit) stood behind the whole replay in the same way.
 * Ranges the game invalidates are remembered; a target inside one is copied to host memory in the submission that drew it, and
 * both kinds go to guest memory when the GPU has finished them: at the game's own fence wait (as rb_land on OpenGL) and at the
 * start of a batch. The invalidate then finds nothing outstanding; otherwise it takes the old path.
 * SSBU_VK_EARLYLAND=0: as before, 2: in-run A/B (off in the odd 300-frame windows), check: compared with the old path. */
static int el_on(void) { static int on = -1; if (on < 0) { const char *e = getenv("SSBU_VK_EARLYLAND"); on = e && !strcmp(e, "check") ? 3 : e ? atoi(e) : 1; } return on == 2 ? !((nvn_front_frame_next() / 300) & 1) : on; }
#define EL_RANGES 16
static struct { volatile LONG64 addr, size; volatile LONG landed, writes; LONG seen; } g_el_range[EL_RANGES];      /* written by guest threads, read here: a torn pair only misses */
static volatile LONG g_el_next;
static int ef_on(void);
static uint64_t g_fenced;                          /* the game has waited for everything up to this submission */
static void el_land(void);
#define EL_TEX 8
static struct { Tex *t; VTex *vt; uint64_t serial; VkBuffer buf; VMem mem; uint64_t cap; } g_el_tx[EL_TEX];      /* t NULL: free */
static LONG64 g_el_tex, g_el_cb, g_cb_rooms;
void nvn_vk_inval_learn(uint64_t addr, uint64_t size) {
    if (!el_on() || size > (256u << 10)) return;
    for (int i = 0; i < EL_RANGES; i++) if ((uint64_t)g_el_range[i].addr == addr && (uint64_t)g_el_range[i].size >= size) return;
    int i = (int)((uint32_t)(InterlockedIncrement(&g_el_next) - 1) % EL_RANGES);
    g_el_range[i].size = 0; g_el_range[i].addr = (LONG64)addr; g_el_range[i].size = (LONG64)size;
}
static int el_known(uint64_t addr, uint64_t size) {      /* one remembered range holds all of it */
    for (int i = 0; i < EL_RANGES; i++) {
        uint64_t a = (uint64_t)g_el_range[i].addr, s = (uint64_t)g_el_range[i].size;
        if (s && a <= addr && addr + size <= a + s) return 1;
    }
    return 0;
}
static void el_written(uint64_t addr, uint64_t size) {      /* =check: the GPU is given the range to write again */
    if (el_on() == 3) for (int i = 0; i < EL_RANGES; i++) if (g_el_range[i].size && (uint64_t)g_el_range[i].addr < addr + size && addr < (uint64_t)(g_el_range[i].addr + g_el_range[i].size)) g_el_range[i].writes++;
}
static int el_mark(uint64_t addr, uint64_t size) {      /* the remembered ranges this overlaps: landed now (for =check) */
    int n = 0;
    for (int i = 0; i < EL_RANGES; i++) {
        uint64_t a = (uint64_t)g_el_range[i].addr, s = (uint64_t)g_el_range[i].size;
        if (s && a < addr + size && addr < a + s) { InterlockedExchange(&g_el_range[i].landed, 1); n++; }
    }
    return n;
}
static int el_read(const CB *c) {                  /* a result the game is known to read */
    for (int i = 0; i < EL_RANGES; i++) {
        uint64_t a = (uint64_t)g_el_range[i].addr, n = (uint64_t)g_el_range[i].size;
        if (n && a < c->addr + c->size && c->addr < a + n) return 1;
    }
    return 0;
}
static void cb_land_known(void) {                  /* between batches: finished compute results over a remembered range */
    if (g_cb_live) return;
    cb_poll();
    for (int i = 0; i < 256 && g_cb_nkept; i++) {
        CB *c = &g_cb[i];
        if (c->state < 3 || c->touch || !(c->stale || c->dirty) || R.done < (c->state == 3 ? c->kserial : c->lserial) || (ef_on() && c->wserial > g_fenced) || !el_mark(c->addr, c->size)) continue;
        if (c->state == 3) cb_kept_land(c, 1); else cb_land_finish(c);
        g_el_cb++;
    }
}
static void cb_cpu_access(uint64_t addr, uint64_t size, int land_cause, int sync_cause) {
    if (!addr || !size) return;
    if (g_cb_nkept) cb_kept_range(addr, size, land_cause);
    if (cb_touches(addr, size)) {
        CB_WHY(sync_cause, addr, size); cb_sync();
        /* cb_sync can turn the just-finished batch's pending ranges into kept
         * buffers. Those were not in this batch's start-of-batch kept index. */
        for (int i = 0; i < g_cb_hi; i++) {
            CB *c = &g_cb[i];
            if (c->state < 3 || !(addr < c->addr + c->size && c->addr < addr + size)) continue;
            if (c->state == 3) cb_kept_land(c, land_cause); else cb_land_force(c, land_cause);
        }
    }
}
static void cb_make_room(void) {                   /* (rare) kept buffers this batch has not used go back to guest memory, after a wait */
    g_cb_rooms++;
    for (int i = 0; i < 256; i++) {
        CB *c = &g_cb[i];
        if (c->state < 3 || c->touch) continue;
        if (c->state == 3) cb_kept_land(c, 0); else cb_land_force(c, 0);
    }
    if (R.recording) cmd_submit(NULL, NULL);
    for (int i = 0; i < NSLOT; i++) slot_wait(&R.slot[i]);
}
/* ONE FRAME IN FLIGHT (2027-01-02), as on OpenGL (nvn_gl.c, job_sync_wait). Every frame the game waits for the fence of the frame
 * before; on the console that frees the memory the GPU read. Here the replay has copied all of it when it reaches the wait, so
 * only what the game reads back has to be there: the targets and compute results it is known to read (EARLY LANDING), each
 * with the submission that wrote it. Those are waited for and landed, and the whole frame BEFORE the fenced one; the GPU goes
 * on drawing while the next frame is built. Anything else the game asks for (nvnMemoryPoolInvalidateMappedRange on a range not seen
 * before, a texel read) waits for itself as always.
 * And a read BEFORE that wait does not wait at all (nvn_vk_result_known). The island reads the shadow fit of the batch it has just
 * submitted once a frame: the result carries the number of its frame, and when the newest is not there yet the game takes the
 * one before [1.0.4: 0x71001c69e4, 0x71001c6cb0]. We made it wait for the whole replay and the whole GPU frame, and the next
 * frame was built only after that. Such results land at the fence wait and nowhere else, so the game always sees the same age
 * of them and the fit does not jump between two frames. SSBU_VK_EARLYFENCE=0: the full wait, 2: in-run A/B (off in the odd 300-frame windows). */
static int ef_on(void) { static int on = -1; if (on < 0) { const char *e = getenv("SSBU_VK_EARLYFENCE"); on = e ? atoi(e) : 1; } return on == 2 ? !((nvn_front_frame_next() / 300) & 1) : on; }
static uint64_t g_fr_end[8];                       /* the last submission of the last presented frames */
static unsigned g_fr_n;
static void ef_frame_end(void) { g_fr_end[g_fr_n++ % 8] = R.serial; }
static volatile LONG64 g_ef_n, g_ef_full, g_ef_reads;
int nvn_vk_result_known(uint64_t addr, uint64_t size) {      /* any thread: 1 = what the game may see of this range is in guest memory */
    static volatile LONG64 at; static volatile LONG same;
    if (!ef_on() || el_on() != 1 || g_cb_keep <= 0 || !el_known(addr, size)) return 0;
    const LONG64 f = (LONG64)g_fenced;      /* a game that asks again and again until the newest is there gets the wait */
    if (at != f) { at = f; same = 0; }
    if (InterlockedIncrement(&same) > 64) return 0;
    InterlockedIncrement64(&g_ef_reads);
    return 1;
}
static void cb_land_written(CB *c) {               /* its dispatches have finished (wserial), the batch's draws need not have */
    const int i = (int)(c - g_cb);
    cg_unguard(i);
    for (int d = 0; d < g_ncdisp; d++) for (int k = 0; k < 16; k++) if (g_cdisp[d].cb[k] == i) g_cdisp[d].cb[k] = -1;      /* (its write mask is not asked any more) */
    c->dirty = 1;
    cb_keep_back(c, NULL);
    if (c->state == 2) g_cb_pending--;
    else if (--g_cb_nkept == 0) { g_kept_lo = ~0ull; g_kept_hi = 0; }
    c->state = 0; c->stale = c->dirty = 0; c->busy = c->touch ? R.serial + 2 : c->kserial; c->touch = 0; g_cb_landver++; g_cb_epoch++; R.gen++;      /* (the batch's draws may still read the buffer) */
    g_el_cb++;
}
static int ef_wait(uint64_t want) {                /* 1 = the game may go on */
    uint64_t need = 0;
    if (!ef_on() || !el_on() || g_cb_keep <= 0 || g_cb_live) return 0;
    for (int i = 0; i < 8; i++) if (g_fr_end[i] < want && g_fr_end[i] > need) need = g_fr_end[i];
    if (!need) return 0;
    for (int i = 0; i < EL_TEX; i++) if (g_el_tx[i].t && g_el_tx[i].serial > need) need = g_el_tx[i].serial;
    for (int i = 0; i < g_cb_hi; i++) {
        CB *c = &g_cb[i];
        if (c->state < 2 || (c->state == 3 && !c->stale) || c->wserial > want || !el_read(c)) continue;
        uint64_t ser = c->state == 4 ? c->lserial : c->wserial;
        if (ser > need) need = ser;
    }
    if (need >= want) return 0;
    for (int i = 0; i < NSLOT; i++) if (R.slot[i].pending && R.slot[i].serial <= need) slot_wait(&R.slot[i]);
    if (R.done < need) R.done = need;
    for (int i = 0; i < g_cb_hi; i++) {
        CB *c = &g_cb[i];
        if (c->state < 2 || (c->state == 3 && !c->stale) || c->wserial > want || !el_read(c)) continue;
        el_mark(c->addr, c->size);
        if (c->state == 4) cb_land_finish(c); else cb_land_written(c);
    }
    if (want > g_fenced) g_fenced = want;
    el_land();
    return 1;
}
static CB *cb_new(uint64_t addr, uint64_t size) {
    CB *c = NULL, *empty = NULL, *victim = NULL;
    el_written(addr, size);
    if (cb_keep_mode() && g_cb_nkept) {            /* SSBU_VK_CBKEEP: the buffer of the last dispatch into this very range, as the GPU left it */
        for (int i = 0; i < g_cb_hi; i++) {
            CB *k = &g_cb[i];
            if (k->state != 3 || k->addr != addr || k->size != size) continue;
            if (g_cb_ww && cb_guest_wrote(k)) { cb_kept_land(k, 4); break; }      /* the game wrote into the range: merged back, then filled again below */
            k->state = 1; k->dirty = 0; g_cb_live++; g_ck_hits++; cb_live_add((int)(k - g_cb));
            if (--g_cb_nkept == 0) { g_kept_lo = ~0ull; g_kept_hi = 0; }
            if (addr < g_live_lo) g_live_lo = addr;
            if (addr + size > g_live_hi) g_live_hi = addr + size;
            return k;
        }
        cb_kept_range(addr, size, 2);
    }
    for (int pass = 0; pass < 2 && !c && !empty && !victim; pass++) {
        if (pass) cb_make_room();                  /* every entry is kept or in flight */
        for (int i = 0; i < 256 && !c; i++) {
            CB *k = &g_cb[i];
            if (k->state || k->busy > R.done) continue;
            if (!k->buf) { if (!empty) empty = k; }
            else if (k->cap >= size && k->cap <= size * 2 + 4096) c = k;
            else if (!victim) victim = k;
        }
    }
    if (!c) {
        c = empty ? empty : victim;
        if (!c) vkd_fail("more than 256 storage buffers written by compute in one batch");
        if (c->buf) { vkDestroyBuffer(V.device, c->buf, NULL); vmem_free(c->mem); c->buf = NULL; }      /* free and not busy: nothing in flight names it */
        if (g_cb_cached < 0) {                     /* read back by the CPU: cached host memory when the device has it */
            g_cb_cached = 0;
            for (uint32_t i = 0; i < D.mp.memoryTypeCount; i++) if ((D.mp.memoryTypes[i].propertyFlags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT)) == (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT)) g_cb_cached = 1;
        }
        VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        VkMemoryRequirements rq;
        c->cap = (size + 4095) & ~(uint64_t)4095;
        bi.size = c->cap; bi.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT; bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VKC(vkCreateBuffer(V.device, &bi, NULL, &c->buf));
        vkGetBufferMemoryRequirements(V.device, c->buf, &rq);
        VkFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | (g_cb_cached ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT : 0);
        int found = 0;
        for (uint32_t i = 0; i < D.mp.memoryTypeCount; i++) if ((rq.memoryTypeBits >> i & 1) && (D.mp.memoryTypes[i].propertyFlags & want) == want) found = 1;
        if (!found) want &= ~(VkFlags)VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
        if (g_cb_dl < 0) g_cb_dl = getenv("SSBU_VK_CBMEM") ? atoi(getenv("SSBU_VK_CBMEM")) : cb_keep_mode() ? 1 : 0;      /* default 1 with SSBU_VK_CBKEEP (the CPU then reads them only at a landing), 0 without */
        if (g_cb_dl == 1) {                        /* round 16: where the GPU writes and reads them without the bus (the CPU reads them only at a landing) */
            VkFlags dl = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            for (uint32_t i = 0; i < D.mp.memoryTypeCount; i++)
                if ((rq.memoryTypeBits >> i & 1) && (D.mp.memoryTypes[i].propertyFlags & dl) == dl && D.mp.memoryHeaps[D.mp.memoryTypes[i].heapIndex].size >= (2ull << 30)) { want = dl; break; }
        }
        c->slow = !(want & VK_MEMORY_PROPERTY_HOST_CACHED_BIT);      /* (write-combined: a CPU read is slow) */
        c->mem = vmem_alloc(rq, want, want & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT ? 3 : 2);
        VKC(vkBindBufferMemory(V.device, c->buf, c->mem.mem, c->mem.off));
        R.cb_made++;
    }
    cb_kept_unindex((int)(c - g_cb));   /* a frozen-index slot at a new address: its order in g_kept_idx would no longer sort */
    c->addr = addr; c->size = size; c->state = 1; c->dirty = 0;
    cb_live_add((int)(c - g_cb));
    if (addr < g_live_lo) g_live_lo = addr;
    if (addr + size > g_live_hi) g_live_hi = addr + size;
    if (g_cb_scan < 0) g_cb_scan = !(getenv("SSBU_VK_CBSCAN") && !atoi(getenv("SSBU_VK_CBSCAN")));
    if ((int)(c - g_cb) + 1 > g_cb_hi) g_cb_hi = (int)(c - g_cb) + 1;
    if (g_cb_merge < 0) g_cb_merge = !(getenv("SSBU_VK_CBMERGE") && !atoi(getenv("SSBU_VK_CBMERGE")));
    if (g_cb_ww < 0) g_cb_ww = !(getenv("SSBU_VK_CBWW") && !atoi(getenv("SSBU_VK_CBWW")));
    if (g_cb_keep > 0 && g_cb_ww) c->ww = cb_ww_query(c);      /* BEFORE the copy: a write between this question and the copy is in the copy and is also seen at the next question (the buffer is then filled once more) */
    if (g_cb_merge) {                              /* the snapshot the copy-back is compared with (cb_land) */
        if (c->snap_cap < size) { free(c->snap); c->snap_cap = (size + 4095) & ~(uint64_t)4095; c->snap = malloc((size_t)c->snap_cap); }
        memcpy(c->snap, P(addr), (size_t)size);
        memcpy(c->mem.map, c->snap, (size_t)size);
    } else
    memcpy(c->mem.map, P(addr), (size_t)size);
    c->stale = 0; g_ck_fills++; g_ck_fill_bytes += (LONG64)size;
    g_cb_live++;
    return c;
}
typedef struct BufRef_ { uint64_t off, size; int zero; VkBuffer buf; } BufRef;
/* V 2026-10-21, SSBU_VK_CBASM (default 1; 0 = as before: the buffers land first): a range a draw or dispatch reads that
 * overlaps compute buffers (live in this batch, or kept) without lying inside one, or lies inside one at an offset its
 * descriptor cannot take, is put together ON THE GPU: guest memory is streamed into a fresh ring slot as for any range,
 * then the overlapping parts are copied over it from the buffers, in command order. What the command reads is what the
 * old path gave it after landing the buffers (compute's bytes inside them, guest memory outside), without the wait and
 * without the CPU reading device memory, and the buffers stay kept. Not when one of them is pending, landing, or kept
 * with a write of the game into its range: the old path then. */
static LONG64 g_asm_l1_t, g_asm_raw_t, g_asm_l2_t, g_asm_rec_t, g_asm_calls, g_asm_early, g_asm_l2bad, g_asm_n0, g_asm_ok;   /* DRAWPROF: cb_assemble segments + outcomes */
static LONG64 g_asm_bnd, g_asm_fb_off, g_asm_fb_pend, g_asm_fb_epoch, g_asm_livesum;   /* DRAWPROF: bounded-collect engagement + fallback reasons */
static int g_cb_asm = -1;
/* SSBU_VK_CBASMBOUND (default on): cb_assemble's collect without walking every slot. During a batch the only
 * overlapping buffers that can be assembled from are the live ones (g_live_idx, slot order) and the kept/landing
 * ones frozen in the sorted batch-start index (g_kept_idx/g_kept_reach, address order): the pending set is empty
 * for the whole replay (cb_batch_start lands or keeps it before the first draw, split submits do not move CB
 * states, and a buffer becomes kept only at a batch start), so the caller gates on !g_cb_pending, on the kept
 * index still being the frozen one (g_cb_epoch unchanged since the freeze: a mid-batch cb_land bumped it and may
 * have kept buffers the index does not list; a frozen slot cb_new reuses at a new address is unindexed there, so
 * the order holds); any ring wrap falls back to the full rescan. The collected set is the old scan's; slot order is restored because the
 * GPU copies are in command order. Returns -1 when the old scan would bail (landing, or kept with a guest write). */
static int cb_asm_collect(uint64_t addr, uint64_t size, int16_t *idx) {
    int n = 0;
    for (int k = 0; k < g_live_n; k++) {
        CB *c = &g_cb[g_live_idx[k]];
        if (c->state == 1 && addr < c->addr + c->size && c->addr < addr + size) idx[n++] = (int16_t)g_live_idx[k];
    }
    if (g_cb_nkept && addr < g_kept_hi && addr + size > g_kept_lo) {
        int lo = 0, hi = g_kept_n;
        while (lo < hi) { int mid = (lo + hi) >> 1; if (g_cb[g_kept_idx[mid]].addr < addr + size) lo = mid + 1; else hi = mid; }
        for (int m = lo - 1; m >= 0 && g_kept_reach[m] > addr; m--) {
            CB *c = &g_cb[g_kept_idx[m]];
            if (c->state < 3 || !(addr < c->addr + c->size && c->addr < addr + size)) continue;
            if (c->state == 4) return -1;
            if (c->wchk != g_cb_batch) { c->wchk = g_cb_batch; c->wrote = (uint8_t)(g_cb_ww > 0 && cb_guest_wrote(c)); }
            if (c->wrote) return -1;
            idx[n++] = g_kept_idx[m];
        }
    }
    for (int a = 1; a < n; a++) { int16_t v = idx[a]; int b = a - 1; while (b >= 0 && idx[b] > v) { idx[b + 1] = idx[b]; b--; } idx[b + 1] = v; }
    return n;
}
static int cb_assemble(uint64_t addr, uint64_t size, BufRef *b) {
    LONG64 a0 = g_dprof > 0 ? tk() : 0;
    if (g_dprof > 0) g_asm_calls++;
    if (g_cb_asm < 0) g_cb_asm = !(getenv("SSBU_VK_CBASM") && !atoi(getenv("SSBU_VK_CBASM")));
    if (!g_cb_asm || g_cb_keep <= 0) return 0;
    /* SSBU_VK_CBASM2 (default on; =0: the old two scans): one scan validates and collects. The second scan existed because
     * ring_raw may wrap the ring (pending buffers become kept); with the wrap count unchanged no state can have moved, and
     * with no overlap at all the streamed copy would only be thrown away (the caller streams the range itself). */
    static int asm2 = -1;
    if (asm2 < 0) asm2 = !(getenv("SSBU_VK_CBASM2") && !atoi(getenv("SSBU_VK_CBASM2")));
    static int asmbound = -1;
    if (asmbound < 0) asmbound = !(getenv("SSBU_VK_CBASMBOUND") && !atoi(getenv("SSBU_VK_CBASMBOUND")));
    const int bounded = asm2 && asmbound && keptidx_on() && cb_liveidx_on() && !g_cb_pending && g_cb_epoch == g_kept_epoch;
    if (g_dprof > 0) {
        if (bounded) { g_asm_bnd++; g_asm_livesum += g_live_n; }
        else if (!(asm2 && asmbound && keptidx_on() && cb_liveidx_on())) g_asm_fb_off++;
        else if (g_cb_pending) g_asm_fb_pend++;
        else g_asm_fb_epoch++;
    }
    static int16_t idx[256];
    int n = 0;
    if (bounded) {
        n = cb_asm_collect(addr, size, idx);
        if (n < 0) { if (g_dprof > 0) { g_asm_l1_t += tk() - a0; g_asm_early++; } return 0; }
    } else for (int i = 0; i < g_cb_hi; i++) {                /* first, without side effects: can it be done? */
        CB *c = &g_cb[i];
        if (!c->state || !(addr < c->addr + c->size && c->addr < addr + size)) continue;
        if (c->state == 2 || c->state == 4) { if (g_dprof > 0) { g_asm_l1_t += tk() - a0; g_asm_early++; } return 0; }
        if (c->state == 3) {
            if (c->wchk != g_cb_batch) { c->wchk = g_cb_batch; c->wrote = (uint8_t)(g_cb_ww > 0 && cb_guest_wrote(c)); }
            if (c->wrote) { if (g_dprof > 0) { g_asm_l1_t += tk() - a0; g_asm_early++; } return 0; }
        }
        if (asm2) idx[n++] = (int16_t)i;
    }
    if (g_dprof > 0) g_asm_l1_t += tk() - a0;
    if (asm2 && !n) { if (g_dprof > 0) g_asm_n0++; return 0; }   /* nothing overlaps: no copy to throw away */
    LONG64 a1 = g_dprof > 0 ? tk() : 0;
    uint64_t wraps0 = R.ring_wraps;
    uint64_t off = ring_raw(P(addr), size);        /* may wrap the ring (wait for everything; pending buffers become kept): asked again below */
    if (g_dprof > 0) g_asm_raw_t += tk() - a1;
    a1 = g_dprof > 0 ? tk() : 0;
    if (!asm2 || R.ring_wraps != wraps0) {
        n = 0;
        for (int i = 0; i < g_cb_hi; i++) {
            CB *c = &g_cb[i];
            if (!c->state || !(addr < c->addr + c->size && c->addr < addr + size)) continue;
            if (c->state == 2 || c->state == 4) { if (g_dprof > 0) { g_asm_l2_t += tk() - a1; g_asm_l2bad++; } return 0; }
            if (c->state == 3) {
                if (c->wchk != g_cb_batch) { c->wchk = g_cb_batch; c->wrote = (uint8_t)(g_cb_ww > 0 && cb_guest_wrote(c)); }
                if (c->wrote) { if (g_dprof > 0) { g_asm_l2_t += tk() - a1; g_asm_l2bad++; } return 0; }
            }
            idx[n++] = (int16_t)i;
        }
    }
    if (g_dprof > 0) g_asm_l2_t += tk() - a1;
    b->buf = R.ring; b->off = off; b->size = size;
    if (!n) { if (g_dprof > 0) g_asm_n0++; return 0; }                              /* landed by a ring wrap meanwhile: the slot holds it all */
    if (g_dprof > 0) a1 = tk();
    pass_end(); cmd_begin();
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(R.cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    for (int k = 0; k < n; k++) {
        CB *c = &g_cb[idx[k]];
        uint64_t lo = addr > c->addr ? addr : c->addr, hi = addr + size < c->addr + c->size ? addr + size : c->addr + c->size;
        VkBufferCopy r = {lo - c->addr, off + (lo - addr), hi - lo};
        vkCmdCopyBuffer(R.cmd, c->buf, R.ring, 1, &r);
        if (c->state == 3) c->touch = 1;           /* named by this batch: not given out again before it has finished (cb_kept_age, cb_kept_land) */
        g_ck_asm_bytes += (LONG64)(hi - lo);
    }
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(R.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    g_ck_asm++;
    if (g_dprof > 0) { g_asm_rec_t += tk() - a1; g_asm_ok++; }
    { static int lg; if (lg++ < 8) printf("nvn_vk_cbkeep: frame %lld: range %llx+%llu put together on the GPU from %d compute buffer(s) (first %llx+%llu) and guest memory, no landing\n", (long long)g_cur_frame, (unsigned long long)addr, (unsigned long long)size, n, (unsigned long long)g_cb[idx[0]].addr, (unsigned long long)g_cb[idx[0]].size); }
    return 1;
}
/* Where a command reads the guest range from: a CB of this batch that contains it, else the stream ring. align: the offset
 * alignment the use needs (storage descriptors), 1 = none. Returns 1 when a CB is bound. */
static LONG64 g_bufref_t, g_bufref_pre_t, g_c2_t, g_kept_iters, g_bufref_n;   /* DRAWPROF: buf_ref work before ring_put, c2_ring, kept-scan length */
static LONG64 g_br_inside, g_br_overlap, g_br_asm, g_br_sync, g_br_kept, g_br_krange, g_br_inside_n, g_br_overlap_n, g_br_asm_n, g_br_sync_n, g_br_krange_n;   /* DRAWPROF: buf_ref pre-ring segments (independent tk() pairs, not the DPP chain) */
/* SSBU_VK_CBNEG (default on, =0 off, 2 in-run A/B): buf_ref fallthroughs repeat most of the time (ring ranges found
 * 7.8 of 9.7 a draw in-batch), and the kept path below redoes three walks per repeat: the containing search, cb_assemble's
 * collect (3.64 calls a draw, all empty on the island) and cb_kept_range. A fallthrough that reached the ring proved, for
 * its (addr, size, align), that no kept buffer binds it and nothing overlapping was left unlanded (cb_kept_range landed
 * what overlapped). Kept-state changes bump g_cb_epoch (cb_land, batch start) or g_cb_landver (a kept buffer lands,
 * starts landing, or is dropped), and the frozen index belongs to one batch (g_cb_batch): the answer stands until a
 * version moves. The live checks above still run every call (their own caches are versioned), so a dispatch creating a
 * live buffer over the range is never hidden. A fallthrough that synced live buffers is not stored (conservative).
 * SSBU_VK_CBNEGRING (default on, =0 off, =2 in-run A/B, =3 on with self-check): a cached fallthrough also keeps the
 * ring offset it got. It is valid while the same batch's R.gen and ring_wraps stand (a wrap waits for the GPU and bumps
 * both), so those repeats skip ring_put's hash/probe and revalidation entirely; a mismatch takes the normal path and
 * refreshes the entry. =3 verifies the cached bytes and fails loudly on divergence. */
typedef struct { uint64_t addr, size, align, roff, rgen, rwraps; uint32_t epoch, landver, batch; } CbNeg;
static CbNeg g_cbneg[8192];   /* direct-mapped: entries fully revalidated */
static LONG64 g_cbneg_hits, g_cbneg_stores, g_cbneg_roff_hits;   /* DRAWPROF */
static int cbneg_on(void) {   /* 1 on (default), 0 off, 2 in-run A/B (off in the odd 300-frame windows) */
    static int mode = -1;
    if (mode < 0) { const char *e = getenv("SSBU_VK_CBNEG"); mode = e ? atoi(e) : 1; }
    return mode == 1 || (mode == 2 && !((nvn_front_frame_next() / 300) & 1));
}
/* SSBU_VK_CBNEGRING: 1 on (default), 0 off, 2 in-run A/B (off in the odd 300-frame windows), 3 (=check)
 * on with self-check. It keeps the cached offset but verifies its bytes against what ring_put would copy,
 * and fails loudly on divergence. It changes no default behavior. */
static int cbnegring_mode(void) {
    static int mode = -1;
    if (mode < 0) { const char *e = getenv("SSBU_VK_CBNEGRING"); mode = e && !strcmp(e, "check") ? 3 : e ? atoi(e) : 1; }
    return mode;
}
static int cbnegring_on(void) { int m = cbnegring_mode(); return m == 1 || m == 3 || (m == 2 && !((nvn_front_frame_next() / 300) & 1)); }
static int cbnegring_check(void) { return cbnegring_mode() == 3; }
static int buf_ref_inner(uint64_t addr, uint64_t size, uint64_t align, BufRef *b) {
    LONG64 bt0 = g_dprof > 0 ? tk() : 0;
    int synced = 0;
    CbNeg *cbneg_stored = NULL;
    b->zero = 0; b->size = size;
    if (g_cb_bound < 0) g_cb_bound = !(getenv("SSBU_VK_CBBOUND") && !atoi(getenv("SSBU_VK_CBBOUND")));      /* round 16, default 1 (=0: cb_inside / cb_overlap are asked for every range as before): a range outside the bounds of the live buffers cannot be inside or overlap one. Proof of the picture: run p16_h_bf5 (old path + this) = p16_d_bfd (this off), all pixels, three frames. NOTE for picture tests on battle_field: the picture has two forms that alternate with the PRESENTED frame number (17-19 % of the pixels, small differences): compare shots whose "saved at presented frame" numbers have the same parity. */
    if (g_cb_live && (!g_cb_bound || (addr < g_live_hi && addr + size > g_live_lo))) {
        LONG64 _t0 = g_dprof > 0 ? tk() : 0;
        CB *c = cb_inside(addr, size);
        if (g_dprof > 0) { g_br_inside += tk() - _t0; g_br_inside_n++; }
        if (c && (addr - c->addr) % align == 0) { b->buf = c->buf; b->off = addr - c->addr; if (g_dprof > 0) { LONG64 _d = tk() - bt0; g_bufref_pre_t += _d; g_bufref_t += _d; g_bufref_n++; } return 1; }
        _t0 = g_dprof > 0 ? tk() : 0;
        int ov = cb_overlap(addr, size);
        if (g_dprof > 0) { g_br_overlap += tk() - _t0; g_br_overlap_n++; }
        if (ov) {
            DPP_BEG();
            _t0 = g_dprof > 0 ? tk() : 0;
            int ok = cb_assemble(addr, size, b);
            if (g_dprof > 0) { g_br_asm += tk() - _t0; g_br_asm_n++; }
            DPP_ADD(DPP_CB_ASM);
            if (ok) { if (g_dprof > 0) { LONG64 _d = tk() - bt0; g_bufref_pre_t += _d; g_bufref_t += _d; g_bufref_n++; } return 1; }
            _t0 = g_dprof > 0 ? tk() : 0;
            CB_WHY(c ? CBW_ALIGN : CBW_READ, addr, size); cb_sync(); synced = 1;
            if (g_dprof > 0) { g_br_sync += tk() - _t0; g_br_sync_n++; }
        }
    }
    if (g_cb_nkept && addr < g_kept_hi && addr + size > g_kept_lo) {
        /* SSBU_VK_CBKEEP: guest memory would be read. A kept buffer that CONTAINS the range holds exactly the bytes the old
         * path would have copied back and streamed (unless the game wrote into the range since: asked once per batch):
         * it is bound as it is (SSBU_VK_CBDRAW=0: it lands first and the range is streamed; landing reads device
         * memory, up to 19 ms: runs p16_e_bfe / p16t_bf_d). Any other overlap: the buffer lands first. */
        static int on = -1;
        if (on < 0) on = !(getenv("SSBU_VK_CBDRAW") && !atoi(getenv("SSBU_VK_CBDRAW")));
        CbNeg *ne = &g_cbneg[(unsigned)(((addr >> 4) ^ (addr >> 13) ^ (size * 0x9E3779B1u)) & 8191)];
        int neghit = cbneg_on() && ne->addr == addr && ne->size == size && ne->align == align && ne->epoch == g_cb_epoch && ne->landver == g_cb_landver && ne->batch == g_cb_batch;
        if (g_dprof > 0 && neghit) g_cbneg_hits++;
        if (neghit && cbnegring_on()) {
            if (ne->roff != ~0ull && ne->rgen == R.gen && ne->rwraps == R.ring_wraps) {
                const uint64_t off = ne->roff;
                cbnegring_check_hit(addr, size, off);
                if (g_dprof > 0) { g_cbneg_roff_hits++; g_bufref_t += tk() - bt0; g_bufref_n++; }
                b->off = off; b->buf = R.ring;
                return 0;
            }
            cbneg_stored = ne;   /* refresh the offset after ring_put below (gen/wraps may have moved) */
        }
        if (!neghit) {
            LONG64 _t1 = g_dprof > 0 ? tk() : 0;
            if (on) {
                int kfound = 0;
                if (keptidx_on()) {
                    /* sorted by addr (cb_kept_index): only entries starting at or before addr can contain it, and the
                     * reach prefix ends the walk when nothing earlier reaches addr either. A candidate found written
                     * is passed over (the old scan stopped): every bound candidate passed its own write check. */
                    int lo = 0, hi = g_kept_n;
                    while (lo < hi) { int mid = (lo + hi) >> 1; if (g_cb[g_kept_idx[mid]].addr <= addr) lo = mid + 1; else hi = mid; }
                    for (int n = lo - 1; n >= 0 && g_kept_reach[n] > addr; n--) {
                        CB *k = &g_cb[g_kept_idx[n]];
                        if (g_dprof > 0) g_kept_iters++;
                        if (k->state != 3 || addr < k->addr || addr + size > k->addr + k->size || (addr - k->addr) % align) continue;
                        if (k->wchk != g_cb_batch) { k->wchk = g_cb_batch; k->wrote = (uint8_t)(g_cb_ww > 0 && cb_guest_wrote(k)); }
                        if (k->wrote) continue;
                        b->buf = k->buf; b->off = addr - k->addr; k->touch = 1; g_ck_drawn++;
                        kfound = 1; break;
                    }
                } else for (int n = 0; n < g_kept_n; n++) {
                    CB *k = &g_cb[g_kept_idx[n]];
                    if (g_dprof > 0) g_kept_iters++;
                    if (k->state != 3 || addr < k->addr || addr + size > k->addr + k->size || (addr - k->addr) % align) continue;
                    if (k->wchk != g_cb_batch) { k->wchk = g_cb_batch; k->wrote = (uint8_t)(g_cb_ww > 0 && cb_guest_wrote(k)); }
                    if (k->wrote) break;
                    b->buf = k->buf; b->off = addr - k->addr; k->touch = 1; g_ck_drawn++;
                    kfound = 1; break;
                }
                if (g_dprof > 0) g_br_kept += tk() - _t1;
                if (kfound) { if (g_dprof > 0) { LONG64 _d = tk() - bt0; g_bufref_pre_t += _d; g_bufref_t += _d; g_bufref_n++; } return 1; }
            } else if (g_dprof > 0) g_br_kept += tk() - _t1;
            _t1 = g_dprof > 0 ? tk() : 0;
            int ok2 = on && cb_assemble(addr, size, b);
            if (g_dprof > 0) { g_br_asm += tk() - _t1; if (on) g_br_asm_n++; }
            if (ok2) { if (g_dprof > 0) { LONG64 _d = tk() - bt0; g_bufref_pre_t += _d; g_bufref_t += _d; g_bufref_n++; } return 1; }
            _t1 = g_dprof > 0 ? tk() : 0;
            cb_kept_range(addr, size, 1);
            if (g_dprof > 0) { g_br_krange += tk() - _t1; g_br_krange_n++; }
            if (!synced && cbneg_on()) {   /* reached the ring: nothing kept binds or overlaps unlanded any more (versions read now, after the landings above) */
                ne->addr = addr; ne->size = size; ne->align = align; ne->epoch = g_cb_epoch; ne->landver = g_cb_landver; ne->batch = g_cb_batch;
                ne->roff = ~0ull; ne->rgen = 0; ne->rwraps = 0;
                cbneg_stored = ne;
                if (g_dprof > 0) g_cbneg_stores++;
            }
        }
    }
    if (g_dprof > 0) g_bufref_pre_t += tk() - bt0;
    DPP_BEG();
    b->off = ring_put(addr, size); b->buf = R.ring;      /* in this order: a ring wrap submits */
    DPP_ADD(DPP_RING_PUT);
    if (cbneg_stored) { cbneg_stored->roff = b->off; cbneg_stored->rgen = R.gen; cbneg_stored->rwraps = R.ring_wraps; }
    if (g_dprof > 0) { g_bufref_t += tk() - bt0; g_bufref_n++; }
    return 0;
}
static int buf_ref(uint64_t addr, uint64_t size, uint64_t align, BufRef *b) { return buf_ref_inner(addr, size, align, b); }
static void compute_pipe_make(VStage *v);
static void compute_dispatch_run(Prog *p, Stage *st, VStage *v, uint32_t gx, uint32_t gy, uint32_t gz);
/* SSBU_VK_NODRAW=1 (tests): no draw or dispatch reaches the driver, so the game's logic runs at speed on a software driver, whose LLVM takes over an hour on some shaders. */
static int vk_nodraw(void) { static int v = -1; if (v < 0) v = getenv("SSBU_VK_NODRAW") != NULL; return v; }
static void compute_dispatch(uint32_t gx, uint32_t gy, uint32_t gz) {
    Prog *p = R.prog[5];
    static int nlog;
    if (vk_nodraw()) return;
    R.dispatches++;
    if (!p) { if (nlog++ < 10) printf("nvn_vk: DispatchCompute with no compute program bound\n"); return; }
    Stage *st = &p->st[5];
    if (!st->code) { nvn_vk_missing("nvnCommandBufferDispatchCompute of a program that has no machine code (assembly text only)"); return; }
    uint32_t key[4] = {0, 0, R.tex_int[5], R.tex_sint[5]};
    VStage *v = vstage_get(p, 5, key, 0);
    if (!v) { nvn_vk_missing("nvnCommandBufferDispatchCompute: the compute stage could not be translated or compiled (the log names the program)"); return; }
    if (v->images) { nvn_vk_missing("a compute program that uses images (nvnCommandBufferBindImage)"); return; }
    if (v->nsmp > 32) { nvn_vk_missing("a compute program with more than 32 samplers"); return; }
    if (!gx || !gy || !gz) return;
    int cp_how = 0;
    if (v->cp_state != 2) { LONG64 t0 = tk(); cp_how = compute_pipe_ensure(v); if (cp_how) { hold_note(cp_how == 1 ? H_PIPE_DRAW : H_PIPE_WAIT, tk() - t0); g_tm[5] += tk() - t0; } }
    if (!v->cp_recorded) { v->cp_recorded = 1; piperec_append(NULL, v, NULL, 1); }
    if (cp_how == 1) {
        g_pipe_miss++;
        printf("nvn_vk: compute program #%d: pipeline made at its first dispatch (%d bytes of machine code, work group %u x %u x %u, constant buffers 0x%x, storage 0x%x written 0x%x, %d samplers)\n", p->serial, st->code_len,
               st->local[0], st->local[1], st->local[2], v->cbufs, v->ssbos, v->ssbo_w, v->nsmp);
    }
    compute_dispatch_run(p, st, v, gx, gy, gz);
}
static void compute_pipe_make(VStage *v) {         /* any thread */
    {
        VkDescriptorSetLayoutBinding b0[40], b1[64];
        int n0 = 0, n1 = 0;
        for (unsigned n = 0; n < 18; n++) if (v->cbufs >> n & 1) { VkDescriptorSetLayoutBinding b = {n, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}; b0[n0++] = b; }
        for (unsigned k = 0; k < 16; k++) if (v->ssbos >> k & 1) { VkDescriptorSetLayoutBinding b = {20 + k, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}; b0[n0++] = b; }
        if (v->ssbo_w) { VkDescriptorSetLayoutBinding b = {38, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}; b0[n0++] = b; }
        for (int i = 0; i < v->nsmp; i++) { VkDescriptorSetLayoutBinding b = {v->smp[i].binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, v->smp[i].unit >= 128 ? MX_BX : 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL}; b1[n1++] = b; }
        for (int i = 0; i < 2; i++) {
            VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            li.bindingCount = (uint32_t)(i ? n1 : n0); li.pBindings = i ? b1 : b0;
            VKC(vkCreateDescriptorSetLayout(V.device, &li, NULL, &v->cdl[i]));
        }
        VkPipelineLayoutCreateInfo pl = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pl.setLayoutCount = 2; pl.pSetLayouts = v->cdl;
        VKC(vkCreatePipelineLayout(V.device, &pl, NULL, &v->cl));
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module = v->mod; ci.stage.pName = "main"; ci.layout = v->cl;
        VkPipeline cp = NULL;
        VkResult r = pw_compute(&ci, &cp);         /* PR #33: vkCreateComputePipelines (g_pcache), measured with SSBU_VK_PREWARM_PROFILE=1 */
        if (r != VK_SUCCESS) vkd_fail("vkCreateComputePipelines (compute stage %u): %s", v->id, vk_result_name(r));
        v->cp = cp;
        InterlockedIncrement64(&R.pipelines);
    }
}
static void compute_dispatch_run(Prog *p, Stage *st, VStage *v, uint32_t gx, uint32_t gy, uint32_t gz) {
    static BufRef bufs[40];
    int nbuf = 0;
    int16_t wcb[16];
    uint64_t al = V.props.limits.minStorageBufferOffsetAlignment ? V.props.limits.minStorageBufferOffsetAlignment : 1;
    pass_end();
    /* textures, then buffers (both may submit: upload, ring wrap, copy-back), then the mask word, then the commands */
    g_ndtex = 0;
    if (stage_texb(v)) bx_scan(5, v); else g_bx_n[5] = 0;
    resolve_stage(5, v);
    if (g_ncdisp == 2048 || g_cb_pending) { CB_WHY(g_ncdisp == 2048 ? CBW_FULL : CBW_OTHER, 0, 0); cb_sync(); }
    uint64_t wm_off = 0;
    for (int attempt = 0; ; attempt++) {           /* a copy-back in here (cb_sync) frees the CBs chosen before it: everything is then chosen again */
        uint32_t epoch = g_cb_epoch;
        const LONG64 wraps0 = R.ring_wraps;
        nbuf = 0;
        memset(wcb, 0xff, sizeof wcb);
        for (unsigned n = 0; n < 18; n++) {
            if (!(v->cbufs >> n & 1)) continue;
            BufRef *b = &bufs[nbuf++];
            b->zero = 0; b->buf = R.ring;
            if (n == 2) { b->off = c2_ring(5); b->size = sizeof R.c2[5]; }
            else if (n == 1 && st->cdata_copy && st->ctl[3]) { b->size = st->ctl[3]; b->off = ring_put((uint64_t)(uintptr_t)st->cdata_copy, b->size); }
            else if (n >= 3 && R.ubo[5][n - 3].addr && R.ubo[5][n - 3].size) buf_ref(R.ubo[5][n - 3].addr, R.ubo[5][n - 3].size, al, b);
            else b->zero = 1;                      /* c0 outside the storage descriptors, or nothing bound: zeros (OpenGL: nothing bound) */
        }
        for (unsigned k = 0; k < 16; k++) {
            if (!(v->ssbos >> k & 1)) continue;
            BufRef *b = &bufs[nbuf++];
            Range r = R.ssbo[5][k];
            b->zero = !(r.addr && r.size); b->buf = R.ring;
            if (b->zero) continue;
            if (!(v->ssbo_w >> k & 1)) { buf_ref(r.addr, r.size, al, b); continue; }
            CB *c = g_cb_live ? cb_inside(r.addr, r.size) : NULL;
            if (c && (r.addr - c->addr) % al) c = NULL;
            if (!c) { if (g_cb_live && cb_overlap(r.addr, r.size)) { CB_WHY(CBW_WRITE, r.addr, r.size); cb_sync(); } c = cb_new(r.addr, r.size); }
            b->buf = c->buf; b->off = r.addr - c->addr; b->size = r.size; wcb[k] = (int16_t)(c - g_cb);
        }
        if (v->ssbo_w) { static const uint32_t zero[4]; wm_off = ring_raw(zero, 16); }
        const int wrapped = R.ring_wraps != wraps0 && ring_redo_on();
        if (epoch == g_cb_epoch && (!wrapped || attempt == 3)) break;
        if (wrapped) g_ring_redo++;
        if (attempt == 3) vkd_fail("compute program #%d: its buffers cannot be bound without a copy-back in between", p->serial);
    }
    nvn_front_ccmp_dispatch(R.ubo[5], R.ssbo[5], v->ssbo_w, st->code, st->code_len, gx, gy, gz);      /* SSBU_COMPUTE_CMP */
    cmd_begin();
    if (g_pt_on > 0 && g_pt_slot[R.cur].last_what != 1) pt_mark(0, 0, 0, 0, 0, 0, 1);
    static VkWriteDescriptorSet w[80];
    static VkDescriptorBufferInfo bi[40];
    static VkDescriptorImageInfo ii[640];
    VkDescriptorSet sets[2];
    int nw = 0, ib = 0;
    sets[0] = set_alloc(v->cdl[0]); sets[1] = set_alloc(v->cdl[1]);
    memset(w, 0, sizeof w);
    for (unsigned n = 0; n < 34; n++) {
        unsigned bit = n < 18 ? v->cbufs >> n & 1 : v->ssbos >> (n - 18) & 1;
        if (!bit) continue;
        BufRef *b = &bufs[ib];
        bi[ib].buffer = b->zero ? R.zero : b->buf; bi[ib].offset = b->zero ? 0 : b->off; bi[ib].range = b->zero ? 65536 : b->size;
        w[nw].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[nw].dstSet = sets[0]; w[nw].dstBinding = n < 18 ? n : 20 + n - 18; w[nw].descriptorCount = 1;
        w[nw].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w[nw].pBufferInfo = &bi[ib]; nw++; ib++;
    }
    if (v->ssbo_w) {
        bi[ib].buffer = R.ring; bi[ib].offset = wm_off; bi[ib].range = 16;
        w[nw].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[nw].dstSet = sets[0]; w[nw].dstBinding = 38; w[nw].descriptorCount = 1;
        w[nw].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w[nw].pBufferInfo = &bi[ib]; nw++; ib++;
    }
    for (int i = 0, it = 0; i < v->nsmp; i++) {
        const int cnt = v->smp[i].unit >= 128 ? MX_BX : 1;      /* a TEX.B array: MX_BX slots */
        for (int q = 0; q < cnt; q++) { ii[it + q].sampler = g_dtex[it + q].smp; ii[it + q].imageView = g_dtex[it + q].view; ii[it + q].imageLayout = g_dtex[it + q].layout; }
        w[nw].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[nw].dstSet = sets[1]; w[nw].dstBinding = v->smp[i].binding; w[nw].descriptorCount = (uint32_t)cnt;
        w[nw].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[nw].pImageInfo = &ii[it]; nw++; it += cnt;
    }
    if (nw) vkUpdateDescriptorSets(V.device, (uint32_t)nw, w, 0, NULL);
    vkCmdBindPipeline(R.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, v->cp);
    vkCmdBindDescriptorSets(R.cmd, VK_PIPELINE_BIND_POINT_COMPUTE, v->cl, 0, 2, sets, 0, NULL);
    if (D.has_ckpt) ckpt_mark(2, 0, gx, gy, gz, 0, 0);
    vkCmdDispatch(R.cmd, gx, gy, gz);
    if (v->ssbo_w) {                               /* what the dispatch wrote is read by later dispatches and draws of this command buffer */
        VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        /* UNIFORM_READ + INDIRECT_COMMAND_READ (2026-12-16 barrier audit): GL's post-dispatch barrier covers
         * SHADER_STORAGE|BUFFER_UPDATE|UNIFORM|VERTEX_ATTRIB|ELEMENT|COMMAND, because later draws read these buffers
         * as uniforms and indirect data too (the island's shadow fit is computed this way and jumped a frame when the
         * barrier missed a consumer). Without them here, a draw reading a compute-written buffer as a UBO (buf_ref
         * hands it the kept CB) had no visibility guarantee. */
        mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(R.cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        for (int k = 0; k < 16; k++) if (wcb[k] >= 0) g_cb[wcb[k]].wserial = R.serial + 1;
        CDisp *d = &g_cdisp[g_ncdisp++];
        d->wm_off = wm_off; d->written = v->ssbo_w; memcpy(d->cb, wcb, sizeof wcb);
    }
}
/* Everything of a draw up to the draw call. topo: NVN primitive. Returns 0 when the draw cannot be done (counted as skipped). */
static uint64_t g_dt_voff[16]; static VkBuffer g_dt_vb[16]; int nvn_front_draw_tag(void);      /* round 17, test (SSBU_DRAWTAG): see dt_vk */
/* MAC2 / V_novids: the vertex layout of the draw into the pipeline key, without VK_EXT_vertex_input_dynamic_state. The
 * same bindings, in the same order, with the same formats, as step 4 of draw_prepare gives vkCmdSetVertexInputEXT on the
 * other devices (2026-10-21: the constant binding's integer format also for ints bit 16 + i, as step 4 does). */
static void vi_key(PKey *k, const uint64_t *voff, uint32_t ints, uint32_t sints) {
    NvkVl l;
    uint32_t bmap[32], nb = 0, na = 0, need_const = 0;
    memset(&l, 0, sizeof l);
    memset(bmap, 0xff, sizeof bmap);
    for (int i = 0; i < 16; i++) {
        uint32_t a = i < R.nattr ? R.vattr[i] : 0;
        int nf = (int)(a & 0xff), stream = (int)((a >> 8) & 31);
        VkFormat f = nf ? vertex_vkfmt(nf) : VK_FORMAT_UNDEFINED;
        l.loc[na] = (uint32_t)i;
        if (f && stream < 16 && voff[stream] != ~0ull) {
            if (bmap[stream] == 0xffffffffu) {
                bmap[stream] = nb;
                if (R.vstream[stream].divisor) { l.rate |= 1u << nb; l.div[nb] = R.vstream[stream].divisor; }
                nb++;
            }
            l.bind[na] = bmap[stream]; l.fmt[na] = (uint32_t)f; l.off[na] = a >> 14; na++;
        } else {                                   /* not supplied: the constant binding, as in step 4 */
            int in = (ints >> i & 1) || (ints >> (16 + i) & 1);
            l.bind[na] = 16; l.fmt[na] = in ? ((sints >> i & 1) ? VK_FORMAT_R32G32B32A32_SINT : VK_FORMAT_R32G32B32A32_UINT) : VK_FORMAT_R32G32B32A32_SFLOAT;
            l.off[na] = in ? 16 : 0;
            need_const = 1; na++;
        }
    }
    if (need_const) {
        for (uint32_t i = 0; i < na; i++) if (l.bind[i] == 16) l.bind[i] = nb;
        l.rate |= 1u << nb; l.div[nb] = 1; nb++;
    }
    l.na = na; l.nb = nb;
#ifdef __APPLE__
    k->vi = l;
#else
    nvk_vl_set(k, nvk_vl_id(&l));
#endif
}
/* SSBU_VK_DRAWPROF=1 (test): draw_prepare's time by part, per draw, printed every 20000 prepared draws (g_dprof: above ring_put) */
static LONG64 g_dprof_t[7], g_dprof_n, g_dprof_last;
static void dprof_mark(int part) { LONG64 t = tk(); g_dprof_t[part] += t - g_dprof_last; g_dprof_last = t; }
#define DPROF(part) do { if (g_dprof > 0) dprof_mark(part); } while (0)
static void dprof_draw_done(void) {
    if (++g_dprof_n < 20000) return;
    LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
    double us = 1e6 / (double)fq.QuadPart / (double)g_dprof_n, all = 0;
    for (int i = 0; i < 7; i++) all += (double)g_dprof_t[i] * us;
    printf("nvn_vk_drawprof: us per draw over %lld draws: stages %.2f, textures %.2f, buffers %.2f, pass+pipeline %.2f, vertex input %.2f, descriptors %.2f, push constants %.2f; all %.2f (frame %lld)\n",
           (long long)g_dprof_n, g_dprof_t[0] * us, g_dprof_t[1] * us, g_dprof_t[2] * us, g_dprof_t[3] * us, g_dprof_t[4] * us, g_dprof_t[5] * us, g_dprof_t[6] * us, all, (long long)nvn_front_frame_next());
    printf("nvn_vk_drawprof:   inside: tex bx_scan %.2f + resolve %.2f; buffers set-up %.2f (of it ring_put %.2f), cb_assemble %.2f, vertex streams %.2f; pass targets %.2f, pipeline look-up %.2f, pass begin %.2f; set 0 allocate %.2f, build %.2f, send %.2f; set 1 look-up %.2f, make %.2f\n",
           g_dpp[DPP_TEXT_BX] * us, g_dpp[DPP_TEXT_RES] * us, g_dpp[DPP_BUF_REF] * us, g_dpp[DPP_RING_PUT] * us, g_dpp[DPP_CB_ASM] * us, g_dpp[DPP_VBUF] * us,
           g_dpp[DPP_PASS_TGT] * us, g_dpp[DPP_PASS_GET] * us, g_dpp[DPP_PASS_BEGIN] * us,
           g_dpp[DPP_DESC_S0ALLOC] * us, g_dpp[DPP_DESC_S0WRITE] * us, g_dpp[DPP_DESC_S0SEND] * us, g_dpp[DPP_DESC_S1LOOK] * us, g_dpp[DPP_DESC_S1SEND] * us);
    printf("nvn_vk_drawprof:   pass begin split us/draw: pre+cmd_begin %.2f, vt_get %.2f, alias+rt %.2f, layout+view %.2f, rest %.2f, begin-rendering %.2f (of %.2f pass begin over %.3f passes/draw, %.1f us/pass)\n",
           g_dpp[DPP_PB_PRE] * us, g_dpp[DPP_PB_VTGET] * us, g_dpp[DPP_PB_ALIAS] * us, g_dpp[DPP_PB_VIEW] * us, g_dpp[DPP_PB_REST] * us, g_dpp[DPP_PB_BEGIN] * us,
           g_dpp[DPP_PASS_BEGIN] * us, (double)g_pb_passes / (double)g_dprof_n, g_pb_passes ? g_dpp[DPP_PASS_BEGIN] * us / ((double)g_pb_passes / (double)g_dprof_n) : 0.0);
    printf("nvn_vk_drawprof:   per draw: %.1f samplers (%.1f from the batch memo), %.1f TEX.B candidates (bx_scan ran for %.3f stage(s), skipped for %.3f); set 0 pushed %.1f, allocated %.1f; buffer bindings 0 / 1-16 / 17-32 / more: %lld / %lld / %lld / %lld\n",
           (double)g_dprof_smp / (double)g_dprof_n, (double)g_dprof_smp_hit / (double)g_dprof_n, (double)g_dprof_bx_cand / (double)g_dprof_n,
           (double)g_dprof_bx_scans / (double)g_dprof_n, (double)g_dprof_bx_skips / (double)g_dprof_n,
           (double)g_dprof_push / (double)g_dprof_n, (double)g_dprof_set0 / (double)g_dprof_n,
           (long long)g_dprof_nb0[0], (long long)g_dprof_nb0[1], (long long)g_dprof_nb0[2], (long long)g_dprof_nb0[3]);
    printf("nvn_vk_drawprof:   recycled descriptor sets per draw: %.2f reused, %.2f allocated (batches of %d)\n",
           (double)g_ub_hit / (double)g_dprof_n, (double)g_ub_new / (double)g_dprof_n, UB_BATCH);
    printf("nvn_vk_drawprof:   stream ring per draw: %.1f ranges (%.1f found in this batch's cache, %.2f fast repeats, %.2f kept from an earlier batch), %.0f bytes copied; look-ups %.2f us, copies %.2f us (with any ring-wrap wait), ring_put whole %.2f us\n",
           (double)g_dprof_puts / (double)g_dprof_n, (double)g_dprof_hits / (double)g_dprof_n, (double)g_dprof_fast / (double)g_dprof_n, (double)g_dprof_kept / (double)g_dprof_n, (double)g_dprof_bytes / (double)g_dprof_n, g_dprof_snap * us, g_dprof_copy * us, g_rp_total * us);
    g_rp_total = 0;
    printf("nvn_vk_drawprof:   compute-buffer searches per draw: %.1f, entries walked %.1f (the old walk over g_cb_hi would have walked %.1f)\n",
           (double)g_dprof_cbq / (double)g_dprof_n, (double)g_dprof_cbit / (double)g_dprof_n, (double)g_dprof_cbold / (double)g_dprof_n);
    printf("nvn_vk_drawprof:   sampler resolve: memo hits %.2f us/draw, misses %.2f/draw costing %.2f us/draw (of it nvn_front_handle %.2f); textures window pre %.2f post %.2f\n",
           g_res_hit_t * us, (double)g_res_miss_n / (double)g_dprof_n, g_res_miss_t * us, g_res_handle_t * us, g_tex_pre_t * us, g_tex_post_t * us);
    g_res_hit_t = g_res_miss_t = g_res_handle_t = g_res_miss_n = 0; g_tex_pre_t = g_tex_post_t = 0;
    printf("nvn_vk_drawprof:   resolve cross-batch memo: %.2f hits/draw costing %.2f us/draw\n",
           (double)g_res_xb_n / (double)g_dprof_n, g_res_xb_t * us);
    g_res_xb_n = g_res_xb_t = 0;
    printf("nvn_vk_drawprof:   resolve miss split us/draw: vt_get %.2f, eview %.2f, layout %.2f, view %.2f, sampler %.2f; outcomes/draw ok %.2f (stored %.2f), shadow %.3f, dummy %.3f, none %.2f\n",
           g_res_vtget_t * us, g_res_eview_t * us, g_res_layout_t * us, g_res_view_t * us, g_res_smp_t * us, (double)g_res_out_ok / (double)g_dprof_n, (double)g_res_out_store / (double)g_dprof_n, (double)g_res_out_shadow / (double)g_dprof_n, (double)g_res_out_dummy / (double)g_dprof_n, (double)g_res_out_none / (double)g_dprof_n);
    g_res_vtget_t = g_res_eview_t = g_res_layout_t = g_res_view_t = g_res_smp_t = g_res_out_store = g_res_out_ok = g_res_out_shadow = g_res_out_dummy = g_res_out_none = 0;
    nvn_front_texprof_dump();
    printf("nvn_vk_drawprof:   textures pre split us/draw: stage_texb %.2f, bx_scan %.2f\n", g_pre_texb_t * us, g_pre_bx_t * us);
    g_pre_texb_t = g_pre_bx_t = 0;
    { uint32_t bmtid, bmsid; uint64_t brej = nvn_front_bl_id_rej(); nvn_front_bl_maxid(&bmtid, &bmsid);
      printf("nvn_vk_drawprof:   bx_scan split us/draw: gather %.2f, bl_scan %.2f, memo %.3f; calls %.4f/draw hit %.4f wwhit %.4f wwmiss %.4f genmiss %.4f rangemiss %.4f (hint %.4f fallback %.4f, strides/call %.2f, words/call %.0f, id-rejected %.1f%% of words, bounds tex %u smp %u)\n",
             g_bx_gather_t * us, g_bx_blscan_t * us, g_bx_memo_t * us,
             (double)g_bx_calls / (double)g_dprof_n, (double)g_bx_hit / (double)g_dprof_n, (double)g_bx_wwhit / (double)g_dprof_n, (double)g_bx_wwmiss / (double)g_dprof_n, (double)g_bx_genmiss / (double)g_dprof_n, (double)g_bx_rangemiss / (double)g_dprof_n,
             (double)g_bx_hint / (double)g_dprof_n, (double)g_bx_fallback / (double)g_dprof_n,
             g_bx_calls ? (double)g_bx_strides / (double)g_bx_calls : 0.0, g_bx_calls ? (double)g_bx_words / (double)g_bx_calls : 0.0,
             g_bx_words ? 100.0 * (double)brej / (double)g_bx_words : 0.0, bmtid, bmsid); }
    g_bx_calls = g_bx_hit = g_bx_wwhit = g_bx_wwmiss = g_bx_genmiss = g_bx_rangemiss = g_bx_hint = g_bx_fallback = g_bx_strides = g_bx_words = g_bx_gather_t = g_bx_blscan_t = g_bx_memo_t = 0;
    printf("nvn_vk_drawprof:   buf_ref %.2f/draw: pre-ring %.2f us/draw, whole %.2f us/draw (ring_put of it); c2_ring %.2f us/draw; kept scan %.1f iters/draw\n",
           (double)g_bufref_n / (double)g_dprof_n, g_bufref_pre_t * us, g_bufref_t * us, g_c2_t * us, (double)g_kept_iters / (double)g_dprof_n);
    g_bufref_t = g_bufref_pre_t = g_c2_t = g_kept_iters = g_bufref_n = 0;
    printf("nvn_vk_drawprof:   buf_ref pre-ring split us/draw: inside %.2f (%.2f/draw), overlap %.2f (%.2f), assemble %.2f (%.2f), sync %.2f (%.2f), kept-lookup %.2f, kept_range %.2f (%.2f)\n",
           g_br_inside * us, (double)g_br_inside_n / (double)g_dprof_n, g_br_overlap * us, (double)g_br_overlap_n / (double)g_dprof_n, g_br_asm * us, (double)g_br_asm_n / (double)g_dprof_n, g_br_sync * us, (double)g_br_sync_n / (double)g_dprof_n, g_br_kept * us, g_br_krange * us, (double)g_br_krange_n / (double)g_dprof_n);
    g_br_inside = g_br_overlap = g_br_asm = g_br_sync = g_br_kept = g_br_krange = g_br_inside_n = g_br_overlap_n = g_br_asm_n = g_br_sync_n = g_br_krange_n = 0;
    printf("nvn_vk_drawprof:   buf_ref kept-neg cache: %.2f hits/draw, %.2f stored/draw, %.2f ring offsets/draw\n",
           (double)g_cbneg_hits / (double)g_dprof_n, (double)g_cbneg_stores / (double)g_dprof_n, (double)g_cbneg_roff_hits / (double)g_dprof_n);
    g_cbneg_hits = g_cbneg_stores = g_cbneg_roff_hits = 0;
    printf("nvn_vk_drawprof:   assemble per draw: loop1 %.2f us, ring_raw %.2f, loop2 %.2f, record %.2f; calls %.2f (early %.2f, l2bail %.2f, empty %.2f, ok %.2f); g_cb_hi %d\n",
           g_asm_l1_t * us, g_asm_raw_t * us, g_asm_l2_t * us, g_asm_rec_t * us, (double)g_asm_calls / (double)g_dprof_n, (double)g_asm_early / (double)g_dprof_n, (double)g_asm_l2bad / (double)g_dprof_n, (double)g_asm_n0 / (double)g_dprof_n, (double)g_asm_ok / (double)g_dprof_n, g_cb_hi);
    g_asm_l1_t = g_asm_raw_t = g_asm_l2_t = g_asm_rec_t = g_asm_calls = g_asm_early = g_asm_l2bad = g_asm_n0 = g_asm_ok = 0;
    printf("nvn_vk_drawprof:   assemble bounded per draw: taken %.2f, fallback off %.2f pending %.2f epoch %.2f, avg live %.1f\n",
           (double)g_asm_bnd / (double)g_dprof_n, (double)g_asm_fb_off / (double)g_dprof_n, (double)g_asm_fb_pend / (double)g_dprof_n, (double)g_asm_fb_epoch / (double)g_dprof_n,
           g_asm_bnd ? (double)g_asm_livesum / (double)g_asm_bnd : 0);
    g_asm_bnd = g_asm_fb_off = g_asm_fb_pend = g_asm_fb_epoch = g_asm_livesum = 0;
    { static int tkdone; if (!tkdone) { tkdone = 1; LONG64 a = tk(), b; for (int i = 0; i < 200000; i++) b = tk(); b = tk(); printf("nvn_vk_drawprof:   tk() costs %.1f ns per call\n", (double)(b - a) * us * (double)g_dprof_n * 1000.0 / 200000.0); } }
    memset(g_dprof_t, 0, sizeof g_dprof_t); g_dprof_n = 0; g_dprof_snap = g_dprof_copy = g_dprof_bytes = g_dprof_hits = g_dprof_puts = g_dprof_kept = g_dprof_fast = 0;
    g_dprof_cbq = g_dprof_cbit = g_dprof_cbold = 0;
    memset(g_dpp, 0, sizeof g_dpp); g_pb_passes = 0; g_dprof_set0 = g_dprof_push = g_dprof_smp = g_dprof_smp_hit = g_dprof_bx_cand = g_dprof_bx_scans = g_dprof_bx_skips = 0;
    memset(g_dprof_nb0, 0, sizeof g_dprof_nb0);
    g_ub_hit = g_ub_new = 0;
}
/* At exit (vk_shutdown_at_exit): draws still queued are left out. On lavapipe a batch of new pipelines held the render
 * thread for minutes and the shutdown job behind it was never reached (every WSL run killed by its timeout, 2026-11-03). */
static volatile LONG g_vk_exiting;
void nvn_vk_exiting(void) { InterlockedExchange(&g_vk_exiting, 1); }
/* SSBU_VK_FASTDRAW (1 the default, 0 off, 2 in-run A/B: off in the odd 300-frame windows): what a draw shares with the
 * draw before it is not looked up again: the pipeline of an equal key, the texture set of an equal list (not bound again
 * while it still is), the primitive restart state. 70-Mii island, 2026-11-03: 4467 draws a frame, 26.9 ms of preparation. */
static int g_fastdraw = -1, g_pr_last = -1, g_fd_n, g_fast_this_draw;
static Pipe *g_fd_p;
static PKey g_fd_k;
static VkDescriptorSet g_fd_set;
static VkDescriptorSetLayout g_fd_dl;
static VkPipelineLayout g_fd_layout;
static VkCommandBuffer g_fd_cmd;                   /* the command buffer g_fd_set is bound in as set 1 (NULL: not known to be) */
static uint64_t g_fd_gen;
static int g_fd_slot = -1;
static VStage *g_fd_vs, *g_fd_fs;
/* Repeat-bind skips (SSBU_VK_FASTDRAW): the vertex-input descriptions and buffers the last draw set, and the set-0
 * set it bound. Both are pure command-buffer state: a hit requires the same command buffer in the same recording
 * epoch (cmd_begin bumps g_cmd_epoch), no vi_dirty/pass-end disturbance for the vertex input, and identical arrays. */
static VkVertexInputBindingDescription2EXT g_vi_bd[17];
static VkVertexInputAttributeDescription2EXT g_vi_ad[16];
static VkBuffer g_vi_vb[17];
static VkDeviceSize g_vi_vo[17];
static uint32_t g_vi_nb, g_vi_na;
static VkCommandBuffer g_vi_cmd;
static uint64_t g_vi_epoch;
static int g_vi_valid;
/* Vertex-input description cache (SSBU_VK_VIDCACHE): the bd/ad arrays built for the last draw, with the raw inputs
 * they were built from (vattr, supplied-stream mask, per-stream stride/divisor, ints/sints) and the stream<-binding
 * map, so a draw with identical inputs reuses the descriptions and only regathers vb/vo (ring offsets change per
 * draw). Exact compares only: a mismatch rebuilds. Mirrors the g_vi_* repeat-bind skip below, but saves the build
 * itself (16 attribute format lookups and memsets) rather than the send. */
static VkVertexInputBindingDescription2EXT g_vid_bd[17];
static VkVertexInputAttributeDescription2EXT g_vid_ad[16];
static uint32_t g_vid_vattr[16];
static struct { uint32_t stride, divisor; } g_vid_vstream[16];
static uint32_t g_vid_stream[17];   /* per binding: the stream it came from, 16 = the constant (0,0,0,1) binding */
static uint32_t g_vid_nattr, g_vid_ints, g_vid_sints, g_vid_nb, g_vid_na, g_vid_supplied;
static int g_vid_valid;
static VkDescriptorSet g_b0_set;
static VkDescriptorSetLayout g_b0_dl;
static VkPipelineLayout g_b0_layout;
static VkCommandBuffer g_b0_cmd;
static uint64_t g_b0_epoch;
static int g_b0_valid;
static VkDescriptorSet g_b1_set;      /* set 1's last bound set in this command buffer (repeat-bind skip, as g_b0 for set 0) */
static VkPipelineLayout g_b1_layout;
static VkCommandBuffer g_b1_cmd;
static uint64_t g_b1_epoch;
static int g_b1_valid;
/* Repeat index-buffer bind skip: pure command-buffer state, like the vertex-input skip. */
static VkBuffer g_ib_buf;
static VkDeviceSize g_ib_off;
static VkIndexType g_ib_type;
static VkCommandBuffer g_ib_cmd;
static uint64_t g_ib_epoch;
static int g_ib_valid;
static void bind_index_buffer(VkBuffer buf, VkDeviceSize off, VkIndexType type) {
    if (g_fast_this_draw && g_ib_valid && g_ib_cmd == R.cmd && g_ib_epoch == g_cmd_epoch && g_ib_buf == buf && g_ib_off == off && g_ib_type == type) return;
    vkCmdBindIndexBuffer(R.cmd, buf, off, type);
    g_ib_buf = buf; g_ib_off = off; g_ib_type = type; g_ib_cmd = R.cmd; g_ib_epoch = g_cmd_epoch; g_ib_valid = 1;
}
/* F12 (vk_present2): one line a draw: its target, programs and the fragment stage's bound textures (memory addresses: what stays the same between frames) */
static Tex *g_flk_tex;               /* TEST: the 1920x1080 format-0x25 texture sampled by program #295 in a logged frame: dumped at its present */
static Tex *g_5390_tex[4];           /* TEST: inputs of program #5390 (the backdrop capture) in a logged frame: dumped at its present */
static void save_bmp_vk(const char *path, VTex *vt);   /* fwd (defined below) */
static Tex *g_step_prev_tgt, *g_step_prev_t0;          /* TEST: previous logged draw's target/tex0 (thumb-chain step dumps) */
static int g_step_prev_prog, g_step_armed, g_step_done, g_step_seq;
static LONG64 g_step_prev_frame;
static void flk_log_draw(void) {
    Tex *c0 = R.ncol ? R.col[0].tex : NULL, *d = R.depth.tex;
    Tex *step_t0 = NULL;
    {   /* TEST (SSBU_VK_BDLOG): dump the PREVIOUS draw's target now (it is recorded, nothing since overwrites it yet),
         * for each step of the 240x135 thumbnail chain (#9243 -> 9600/9601 ping-pong -> 9248 LUT -> 9250 -> #5390),
         * in the first frame the chain is seen whole (armed by a 240 target sampling the 960x540 scene). One-shot:
         * the #5390 1920 output ends the sequence. save_bmp_vk/read_region submits and waits mid-stream. */
        LONG64 fr = nvn_front_frame_next();
        if (g_step_prev_frame != fr) { g_step_armed = 0; g_step_seq = 0; }
        if (bdlog_on() && !g_step_done && g_step_armed && g_step_prev_tgt && !g_step_prev_tgt->dead && g_step_prev_tgt->vk && g_step_prev_frame == fr) {
            Tex *pt = g_step_prev_tgt;
            int is240 = pt->b.format == 0x25 && pt->b.width == 240 && pt->b.height == 135;
            int islut = pt->b.format == 0x3f && pt->b.width == 8 && pt->b.height == 8 && g_step_prev_t0 && g_step_prev_t0->b.width == 240 && g_step_prev_t0->b.height == 135;
            int isbig = pt->b.format == 0x25 && pt->b.width == 1920 && pt->b.height == 1080 && g_step_prev_t0 && g_step_prev_t0->b.width == 240 && g_step_prev_t0->b.height == 135;
            if (is240 || islut || isbig) {
                char path[96];
                snprintf(path, sizeof path, "flicker/step%lld_%02d_p%d.bmp", (long long)fr, g_step_seq, g_step_prev_prog);
                printf("bdlog: step dump frame %lld seq %d prog #%d target %p %dx%d fmt 0x%x -> %s%c", (long long)fr, g_step_seq, g_step_prev_prog, (void *)pt->mem, pt->b.width, pt->b.height, (int)pt->b.format, path, 10);
                fflush(stdout);
                save_bmp_vk(path, (VTex *)pt->vk);
                if (isbig || ++g_step_seq > 24) g_step_done = 1;
            }
        }
    }
    printf("draw: frame %lld target %p %dx%d format 0x%x depth %p vs #%d fs #%d textures:", (long long)nvn_front_frame_next(), c0 ? (void *)c0->mem : NULL, c0 ? c0->b.width : 0, c0 ? c0->b.height : 0, c0 ? (int)c0->b.format : 0,
           d ? (void *)d->mem : NULL, R.prog[0] ? R.prog[0]->serial : -1, R.prog[1] ? R.prog[1]->serial : -1);
    if (c0) {   /* TEST (SSBU_VK_BDLOG): the target's view and whether the stages touch gl_Layer (the LUT-build draw) */
        View *tv = &R.col[0].view;
        int glv = 0, glf = 0;
        for (int s2 = 0; s2 < 2; s2++) {
            Stage *st = R.prog[s2] ? &R.prog[s2]->st[s2] : NULL;
            if (!st || !st->text || st->len <= 0) continue;
            for (int i2 = 0; i2 + 8 <= st->len; i2++) if (!memcmp(st->text + i2, "gl_Layer", 8)) { if (s2 == 0) glv = 1; else glf = 1; break; }
        }
        printf("[tgt0 %dx%dx%d tg%d vset%x vfmt%x lvl%d+%d lay%d+%d passlay%d glayer vs%d fs%d]", c0->b.width, c0->b.height, c0->b.depth, (int)c0->b.target,
               (int)tv->set, (int)tv->format, (int)tv->lvl0, (int)tv->nlvl, (int)tv->lay0, (int)tv->nlay, R.pass_layers, glv, glf);
    }
    for (int u = 0; u < 32; u++) if (R.nvn_tex[1][u]) {
        Tex *t = NULL; View v; SamplerParams sp;
        int ok = (nvn_front_handle(R.tpool, R.spool, R.nvn_tex[1][u], &t, &v, &sp) & 1) && t;
        printf(" %d:%p", u, ok ? (void *)t->mem : NULL);
        if (ok && u < 4) printf("[%x %dx%dx%d g%llx v%x s%d%d%d%d l%d+%d]", (int)t->b.format, t->b.width, t->b.height, t->b.depth, (unsigned long long)t->guest, (int)v.format, v.swz[0], v.swz[1], v.swz[2], v.swz[3], v.lvl0, v.nlvl);
        if (ok && u < 4) printf("[A %llx rt%lld at%lld gw%d win%d vk%d d%d]", t->alias_from ? (unsigned long long)t->alias_from->guest : 0ull, t->rt_tick, t->alias_tick, t->gpu_written, wintex_is(t), t->vk ? (int)((VTex *)t->vk)->fmt : -1, t->dirty);
        if (ok && u == 0 && t->b.format == 0x25 && t->b.width == 1920 && t->b.height == 1080 && R.prog[1] && R.prog[1]->serial == 295) g_flk_tex = t;
        if (ok && u < 4 && R.prog[1] && R.prog[1]->serial == 5390) g_5390_tex[u] = t;
        if (ok && u == 0) step_t0 = t;
    }
    printf("%c", 10);
    g_step_prev_tgt = c0; g_step_prev_t0 = step_t0; g_step_prev_frame = nvn_front_frame_next();
    g_step_prev_prog = R.prog[1] ? R.prog[1]->serial : -1;
    if (c0 && c0->b.format == 0x25 && c0->b.width == 240 && c0->b.height == 135 && step_t0 && step_t0->b.width == 960 && step_t0->b.height == 540) g_step_armed = 1;   /* first thumb-chain draw: 960x540 -> 240 */
}
/* Word-wise key mix for the set-1 descriptor cache (was byte-wise fnv over every field: a serial multiply chain per
 * byte, ~0.1-0.2 us a draw). Keys live only inside one command-buffer generation, so the hash need only distribute. */
static inline uint64_t keymix(uint64_t h, uint64_t x) {
    uint64_t z = x + 0x9E3779B97F4A7C15ULL + h;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}
static int draw_prepare(unsigned prim) {
    if (g_vk_exiting || vk_nodraw()) return 0;
    if (g_flk_log) flk_log_draw();
    if (g_fastdraw < 0) g_fastdraw = getenv("SSBU_VK_FASTDRAW") ? atoi(getenv("SSBU_VK_FASTDRAW")) : 1;
    const int fast = g_fastdraw == 1 || (g_fastdraw == 2 && !((nvn_front_frame_next() / 300) & 1));
    g_fast_this_draw = fast;
    if (!g_dprof) g_dprof = getenv("SSBU_VK_DRAWPROF") && atoi(getenv("SSBU_VK_DRAWPROF")) ? 1 : -1;
    if (g_dprof > 0) g_dprof_last = tk();
    {   /* TEST (SSBU_VK_UILOG): the state of the draws into the window texture in the logged frame */
        static int uil = -2; if (uil == -2) uil = getenv("SSBU_VK_UILOG") ? atoi(getenv("SSBU_VK_UILOG")) : -1;
        Tex *c0 = R.ncol ? R.col[0].tex : NULL;
        if (uil > 0 && g_battle_frames == uil && c0 && wintex_is(c0))
            printf("nvn_vk_windraw: off %d targets %d vp %.0f %.0f %.0f %.0f (%d) sc %d %d %d %d (%d) mask %x blend %x pass %dx%d prim %u\n", R.render_off, R.have_targets, R.viewport[0], R.viewport[1], R.viewport[2], R.viewport[3],
                   R.have_viewport, R.scissor[0], R.scissor[1], R.scissor[2], R.scissor[3], R.have_scissor, (unsigned)R.chanmask, (unsigned)R.blend_on, R.pass_w, R.pass_h, prim);
    }
    static const int8_t topo[7] = {VK_PRIMITIVE_TOPOLOGY_POINT_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_LIST, VK_PRIMITIVE_TOPOLOGY_LINE_STRIP, VK_PRIMITIVE_TOPOLOGY_LINE_STRIP, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN};      /* prim 2 (line loop; no Vulkan topology): a strip, the closing segment is added by the draw ops (issue #55) */
    static const uint8_t tclass[7] = {0, 1, 1, 1, 2, 2, 2};
    if (!R.have_targets || R.render_off) return 0;
    if (prim > 6 || topo[prim] < 0) { static char msg[64]; snprintf(msg, sizeof msg, "a draw with NVN primitive type %u", prim); nvn_vk_missing(msg); return 0; }
    if (!R.prog[0]) return 0;
    if (R.prog[2] || R.prog[3] || R.prog[4]) { nvn_vk_missing("a draw with a geometry or tessellation stage"); return 0; }
    uint32_t ints = 0, sints = 0;
    for (int i = 0; i < 16 && i < R.nattr; i++) {
        int nf = (int)(R.vattr[i] & 0xff), k = nf >= 0x6D ? nf - 0x6D : (nf - 1) % 12;
        if (((nf >= 1 && nf <= 0x30) || (nf >= 0x6D && nf <= 0x78)) && (k == 2 || k == 3 || k == 7 || k == 8 || k == 10 || k == 11)) { ints |= 1u << i; if (k == 3 || k == 8 || k == 11) sints |= 1u << i; }
        if (nf == 0x3E) ints |= 1u << i;
        if (nf == 0x6A) { ints |= 1u << i; sints |= 1u << i; }
        if (nf == 0x69 && vfmt_snorm_emu()) ints |= 1u << (16 + i);      /* fetched as R32_UINT, decoded by the vertex code */
    }
    uint32_t key0[4] = {ints, sints, R.tex_int[0], R.tex_sint[0]}, key1[4] = {0, 0, R.tex_int[1], R.tex_sint[1]};
    int depth_only = !R.prog[1];
    /* fragment inputs the vertex code never writes are declared by a vertex variant of their own, left at (0, 0, 0, 1). Session 4:
     * the variant the program used last is asked for first (session 3 asked for the plain one at every draw of such a pair,
     * which hashed the machine code each time). */
    VStage *cur = R.prog[0]->st[0].vk;
    VStage *fs = depth_only ? NULL : vstage_get(R.prog[1], 1, key1, 0), *vs = vstage_get(R.prog[0], 0, key0, cur ? cur->fo : 0);
    if (vs) { uint32_t need = fs ? fs->in_attr & ~(vs->out_attr & ~vs->fo) : 0; if (need != vs->fo) vs = vstage_get(R.prog[0], 0, key0, need); }
    if (g_skip_flag) { g_skip_flag = 0; if (!vs || (!depth_only && !fs)) return 0; }      /* shader_wait = skip: the draw is left out (counted in vstage_get) */
    if (!vs || (!depth_only && !fs)) { nvn_vk_missing("a draw whose vertex or fragment stage could not be translated or compiled (the log names the stage)"); return 0; }
    fsw_flush();        /* the previous writing draw's SSBO writes are visible to this draw's reads */
    DPROF(0);
    {   static int uil = -2; if (uil == -2) uil = getenv("SSBU_VK_UILOG") ? atoi(getenv("SSBU_VK_UILOG")) : -1;      /* TEST: the window texture's draws: their stages */
        Tex *c0 = R.ncol ? R.col[0].tex : NULL;
        if (uil > 0 && g_battle_frames == uil && c0 && wintex_is(c0)) {
            printf("nvn_vk_windraw: stages 0_id%d 1_id%d (programs #%d #%d)\n", vs->id, fs ? fs->id : 0, R.prog[0]->serial, R.prog[1] ? R.prog[1]->serial : 0);
            const Range *u = &R.ubo[0][0], *vb = &R.vbuf[0];
            printf("nvn_vk_windraw: c3 at %llx (%llu bytes):", (unsigned long long)u->addr, (unsigned long long)u->size);
            for (int k = 8; k < 24 && u->addr && (uint64_t)(k * 4 + 4) <= u->size; k++) { float f; memcpy(&f, (const uint8_t *)P(u->addr) + k * 4, 4); printf(" %g", f); }
            printf("\nnvn_vk_windraw: vertex buffer 0 at %llx (%llu bytes):", (unsigned long long)vb->addr, (unsigned long long)vb->size);
            for (int k = 0; k < 12 && vb->addr && (uint64_t)(k * 4 + 4) <= vb->size; k++) { float f; memcpy(&f, (const uint8_t *)P(vb->addr) + k * 4, 4); printf(" %g", f); }
            printf("\n");
        }
    }
    if (D.has_ckpt) { g_dvs = vs; g_dfs = fs; }    /* PR #32: for the device loss report's draw markers */

    /* 1. textures (may upload, change layouts, end the pass) */
    LONG64 texw0 = g_dprof > 0 ? tk() : 0;
    g_ndtex = 0;
    DPP_BEG();
    /* The TEX.B candidates are only read by a stage that declares a TEX.B sampler (unit 128 +): bx_scan walked up to 15
     * constant buffers of a stage that could not use the result. SSBU_VK_BXSKIP=0: scan every stage, as before (A/B). */
    static int bxskip = -1;
    if (bxskip < 0) bxskip = !(getenv("SSBU_VK_BXSKIP") && !atoi(getenv("SSBU_VK_BXSKIP")));
    LONG64 _pt0 = g_dprof > 0 ? tk() : 0;
    int bxt0 = bxskip ? stage_texb(vs) : 1, bxt1 = fs && (bxskip ? stage_texb(fs) : 1);
    if (g_dprof > 0) g_pre_texb_t += tk() - _pt0;
    _pt0 = g_dprof > 0 ? tk() : 0;
    if (bxt0) bx_scan(0, vs); else g_bx_n[0] = 0;
    if (bxt1) bx_scan(1, fs); else g_bx_n[1] = 0;
    if (g_dprof > 0) g_pre_bx_t += tk() - _pt0;
    if (g_dprof > 0) { g_dprof_bx_scans += (LONG64)bxt0 + bxt1; g_dprof_bx_skips += (LONG64)!bxt0 + (fs && !bxt1); }
    DPP_ADD(DPP_TEXT_BX);
    LONG64 texr1 = texw0;
    if (g_dprof > 0) { texr1 = tk(); g_tex_pre_t += texr1 - texw0; }
    g_cc_used = 0;                       /* this draw's own shadow use only: a compute dispatch's resolve_stage may have left it set, which would skip the post-resolve invalidation below (issue #41 follow-up) */
    resolve_stage(0, vs);
    if (fs) resolve_stage(1, fs);
    DPP_ADD(DPP_TEXT_RES);
    {   /* 2026-12-25 (issues #29/#34, #41): a draw that CAN write an attached target stales its sampled-while-bound copy
         * HERE, after the resolve (so this draw's own fresh copy stays valid for this draw; its write costs the NEXT
         * reader a retake). Depth: test + write enabled, or a stencil write. Colour: any channel of the attachment.
         * This replaces both the retake-before-every-feedback-draw (which ended the pass for each one, dozens of times
         * a frame on the island) and the colour-only !g_cc_used sweep (which missed a copy-using writer, relying on the
         * per-draw retake). g_cc_used stays as bookkeeping of a colour-copy use in this draw. */
        if (R.depth.tex && R.depth.tex->vk) {
            VTex *dvt = (VTex *)R.depth.tex->vk;
            if (dvt->shadow && (((R.ds & 3) == 3) || (((R.ds >> 2) & 1) && (R.swmask[0] | R.swmask[1])))) dvt->shadow_ok = 0;
        }
        for (int k = 0; k < R.ncol; k++)
            if (R.col[k].tex && R.col[k].tex->vk && ((R.chanmask >> (k * 4)) & 15)) {
                VTex *cvt = (VTex *)R.col[k].tex->vk;
                if (cvt->shadow) cvt->shadow_ok = 0;
            }
        g_cc_used = 0;
    }
    if (g_dprof > 0) g_tex_post_t += tk() - texr1;
    DPROF(1);
    /* 2. buffers: every range the draw reads, into the ring (may wrap the ring = submit) */
    static BufRef bufs[80];
    static uint32_t bufs_bind[80];   /* the set-0 binding of bufs[i], recorded where the entry is made (SSBU_VK_BSET0FAST, below) */
    int nbuf, redo = 0;
    uint64_t sal = V.props.limits.minStorageBufferOffsetAlignment ? V.props.limits.minStorageBufferOffsetAlignment : 1;
    LONG64 wraps0;
collect:                                           /* again when the ring wrapped before the draw was complete (g_ring_redo) */
    wraps0 = R.ring_wraps;
    nbuf = 0;
    if (g_draw_ib.out) buf_ref(g_draw_ib.addr, g_draw_ib.size, g_draw_ib.align, g_draw_ib.out);
    DPP_BEG();
    for (int s = 0; s < (fs ? 2 : 1); s++) {
        VStage *v = s ? fs : vs;
        Stage *st = &R.prog[s]->st[s];
        for (unsigned n = 1; n < 18; n++) {
            if (!(v->cbufs >> n & 1)) continue;
            BufRef *b = &bufs[nbuf];
            bufs_bind[nbuf++] = 40u * (unsigned)s + n;
            b->zero = 0; b->buf = R.ring;
            if (n == 2) { LONG64 ct0 = g_dprof > 0 ? tk() : 0; b->off = c2_ring(s); if (g_dprof > 0) g_c2_t += tk() - ct0; b->size = sizeof R.c2[s]; }
            else if (n == 1 && st->cdata_copy && st->ctl[3]) { b->size = st->ctl[3]; b->off = ring_put((uint64_t)(uintptr_t)st->cdata_copy, b->size); }
            else if (n >= 3 && R.ubo[s][n - 3].addr && R.ubo[s][n - 3].size) buf_ref(R.ubo[s][n - 3].addr, R.ubo[s][n - 3].size, sal, b);
            else b->zero = 1;
        }
        for (unsigned k = 0; k < 16; k++) {
            if (!(v->ssbos >> k & 1)) continue;
            BufRef *b = &bufs[nbuf];
            bufs_bind[nbuf++] = 40u * (unsigned)s + 20u + k;
            b->zero = !(R.ssbo[s][k].addr && R.ssbo[s][k].size); b->buf = R.ring;
            if (!b->zero && (v->ssbo_w >> k & 1) && fsw_on()) {
                /* a stage that writes this slot: bind a kept compute buffer, as compute_dispatch_run does, so the
                 * writes survive the draw and land in guest memory (OpenGL's kept CBuf for the same programs). The
                 * ring copy written to before was thrown away. Selection mirrors the dispatch: a live buffer over
                 * the range syncs first, then a fresh one is filled from guest memory. */
                Range r = R.ssbo[s][k];
                CB *c = g_cb_live ? cb_inside(r.addr, r.size) : NULL;
                if (c && (r.addr - c->addr) % sal) c = NULL;
                if (!c) { if (g_cb_live && cb_overlap(r.addr, r.size)) { CB_WHY(CBW_WRITE, r.addr, r.size); cb_sync(); } c = cb_new(r.addr, r.size); }
                b->buf = c->buf; b->off = r.addr - c->addr; b->size = r.size;
                g_fsw_pending = 1;
                if (++g_fsw_draws <= 5) printf("nvn_vk: program #%d %s stage writes storage buffer %u (%llu bytes): bound a kept buffer so the writes land in guest memory\n", R.prog[s]->serial, s ? "fragment" : "vertex", k, (unsigned long long)r.size);
            }
            else if (!b->zero) buf_ref(R.ssbo[s][k].addr, R.ssbo[s][k].size, sal, b);
        }
    }
    DPP_ADD(DPP_BUF_REF);
    /* vertex streams: only the ones an attribute names (a stale binding of another mesh is not read, and is not copied) */
    uint64_t voff[16];
    VkBuffer vbufs[16];
    uint32_t streams = 0;
    int from_cb = 0;
    for (int i = 0; i < 16 && i < R.nattr; i++) if (R.vattr[i] & 0xff) streams |= 1u << ((R.vattr[i] >> 8) & 31);
    DPP_BEG();
    for (int i = 0; i < 16; i++) {
        BufRef b;
        voff[i] = ~0ull; vbufs[i] = R.ring;
        if (!(streams >> i & 1) || !R.vbuf[i].addr || !R.vbuf[i].size) continue;
        from_cb |= buf_ref(R.vbuf[i].addr, R.vbuf[i].size, 1, &b);
        voff[i] = b.off; vbufs[i] = b.buf;
    }
    DPP_ADD(DPP_VBUF);
    if (nvn_front_draw_tag()) { memcpy(g_dt_voff, voff, sizeof g_dt_voff); memcpy(g_dt_vb, vbufs, sizeof g_dt_vb); }      /* round 17, test (SSBU_DRAWTAG) */
    DPROF(2);
    /* 3. pass and pipeline */
    DPP_BEG();
    if (!pass_begin()) return 0;
    DPP_ADD(DPP_PASS_BEGIN);
    if (R.ring_wraps != wraps0 && ring_redo_on() && redo++ < 3) { g_ring_redo++; goto collect; }
    R.cb_draws += from_cb;
    PKey k;
    memset(&k, 0, sizeof k);
    k.vs = vs->id; k.fs = fs ? fs->id : 0; k.topo_class = tclass[prim]; k.logic = R.logic; k.sshade = fs ? (uint8_t)R.prog[1]->sample_shading : 0;
    if (!D.has_eds3) {                             /* without extended dynamic state 3 this state is part of the key */
        k.chanmask = R.chanmask; k.sample_mask = R.sample_mask; k.poly = R.poly[2] < 3 ? R.poly[2] : 2;
        k.a2c = R.ms[1] != 0; k.dclamp = R.depth_clamp && D.f2.features.depthClamp; k.blend_on = R.blend_on;
        memcpy(k.blend, R.blend, sizeof k.blend);
    }
    if (!D.has_vids) vi_key(&k, voff, ints, sints);      /* MAC2 / V_novids */
    DPP_BEG();
    pkey_targets(&k);
    DPP_ADD(DPP_PASS_TGT);
    DPP_BEG();
    Pipe *p;
    if (fast && g_fd_p && !memcmp(&k, &g_fd_k, sizeof k)) p = g_fd_p;      /* (a Pipe lives until the device goes) */
    else { p = pipe_get(&k, vs, fs); if (p) { g_fd_k = k; g_fd_p = p; } }
    if (!p) return 0;                              /* shader_wait = skip: the pipeline is being made by a worker, the draw is left out (counted in pipe_get) */
    DPP_ADD(DPP_PASS_GET);
    if (!R.pipe_bound) { R.dyn3_dirty = 1; g_dyn_ok = 0; g_dyn3_ok = 0; g_topo_last = -1; g_pr_last = -1; g_fd_cmd = NULL; }      /* a new command buffer, or a pipeline of our own with static state was bound */
    if (R.pipe_bound != p) { vkCmdBindPipeline(R.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->p); R.pipe_bound = p; }
    if (R.dyn_dirty) { set_dynamic_state(); R.dyn_dirty = 0; }
    if (D.has_eds3 && (R.dyn3_dirty || R.dyn3_samples != k.samples)) { set_dynamic_state3(k.samples); R.dyn3_dirty = 0; }
    if (g_topo_last != (int)topo[prim]) { vkCmdSetPrimitiveTopology(R.cmd, (VkPrimitiveTopology)topo[prim]); g_topo_last = (int)topo[prim]; }
    {   const int pr = R.restart && ((D.has_plr && !(g_vk_test & 16)) || prim == 3 || prim == 5 || prim == 6);      /* SSBU_VK_TEST bit 16 (session 14, test): no restart in list topologies */
        if (!fast || pr != g_pr_last) { vkCmdSetPrimitiveRestartEnable(R.cmd, pr); g_pr_last = pr; }
    }
    DPROF(3);
    /* 4. vertex input */
    {
        VkVertexInputBindingDescription2EXT bd[17];
        VkVertexInputAttributeDescription2EXT ad[16];
        VkBuffer vb[17];
        VkDeviceSize vo[17];
        uint32_t nb = 0, na = 0, bmap[32], need_const = 0, bind_stream[17];
        /* SSBU_VK_VIDCACHE (default on, =0: rebuild every draw, as before; =2: in-run A/B): reuse the last draw's
         * bd/ad when every input they depend on is unchanged (vattr, which streams are supplied, their
         * stride/divisor, ints/sints). vb/vo are still regathered below from this draw's ring offsets, and the
         * g_vi_* repeat-bind skip after the build sees identical arrays either way. */
        static int vidcache = -1;
        if (vidcache < 0) { const char *e = getenv("SSBU_VK_VIDCACHE"); vidcache = e ? atoi(e) : 1; }
        const int use_vidc = vidcache == 1 || (vidcache == 2 && !((nvn_front_frame_next() / 300) & 1));
        uint32_t supplied = 0;
        for (int s = 0; s < 16; s++) if (voff[s] != ~0ull) supplied |= 1u << s;
        const int na16 = R.nattr < 0 ? 0 : R.nattr > 16 ? 16 : R.nattr;
        const int vid_hit = use_vidc && g_vid_valid && g_vid_nattr == (uint32_t)R.nattr && g_vid_ints == ints && g_vid_sints == sints && g_vid_supplied == supplied &&
                            !memcmp(g_vid_vattr, R.vattr, sizeof(uint32_t) * (size_t)na16) && !memcmp(g_vid_vstream, R.vstream, sizeof g_vid_vstream);
        if (vid_hit) {
            nb = g_vid_nb; na = g_vid_na;
            memcpy(bd, g_vid_bd, sizeof bd[0] * nb); memcpy(ad, g_vid_ad, sizeof ad[0] * na);
            for (uint32_t i = 0; i < nb; i++) { uint32_t st = g_vid_stream[i]; if (st == 16) { vb[i] = R.zero; vo[i] = 65536; } else { vb[i] = vbufs[st]; vo[i] = voff[st]; } }
        } else {
        memset(bmap, 0xff, sizeof bmap);
        for (int i = 0; i < 16; i++) {
            uint32_t a = i < R.nattr ? R.vattr[i] : 0;
            int nf = (int)(a & 0xff), stream = (int)((a >> 8) & 31);
            VkFormat f = nf ? vertex_vkfmt(nf) : VK_FORMAT_UNDEFINED;
            if (nf && !f) { static char msg[64]; snprintf(msg, sizeof msg, "vertex attribute format 0x%x", nf); nvn_vk_missing(msg); }
            if (nf && f) {   /* 2026-10-20 (render bugs V): each vertex format once in the log, with this GPU's support for it */
                static uint8_t seen[256];
                if (!seen[nf & 255]) { VkFormatProperties fp; memset(&fp, 0, sizeof fp); vkGetPhysicalDeviceFormatProperties(V.gpu, f, &fp); seen[nf & 255] = 1;
                    printf("nvn_vk_vfmt: vertex attribute format 0x%x -> VkFormat %d: %s\n", nf, (int)f, (fp.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) ? "a vertex format on this GPU" : "NOT a vertex format on this GPU"); }
            }
            memset(&ad[na], 0, sizeof ad[na]);
            ad[na].sType = VK_STRUCTURE_TYPE_VERTEX_INPUT_ATTRIBUTE_DESCRIPTION_2_EXT; ad[na].location = (uint32_t)i;
            if (f && stream < 16 && voff[stream] != ~0ull) {
                if (bmap[stream] == 0xffffffffu) {
                    bmap[stream] = nb;
                    memset(&bd[nb], 0, sizeof bd[nb]);
                    bd[nb].sType = VK_STRUCTURE_TYPE_VERTEX_INPUT_BINDING_DESCRIPTION_2_EXT; bd[nb].binding = nb; bd[nb].stride = R.vstream[stream].stride;
                    bd[nb].inputRate = R.vstream[stream].divisor ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX; bd[nb].divisor = R.vstream[stream].divisor ? R.vstream[stream].divisor : 1;
                    vb[nb] = vbufs[stream]; vo[nb] = voff[stream]; bind_stream[nb] = (uint32_t)stream; nb++;
                }
                ad[na].binding = bmap[stream]; ad[na].format = f; ad[na].offset = a >> 14; na++;
            } else if (vs->dep >> i & 1 || 1) {       /* not supplied: (0, 0, 0, 1), as OpenGL's current attribute value; integer inputs take the integer copy */
                ad[na].binding = 16; ad[na].format = (ints >> i & 1) || (ints >> (16 + i) & 1) ? ((sints >> i & 1) ? VK_FORMAT_R32G32B32A32_SINT : VK_FORMAT_R32G32B32A32_UINT) : VK_FORMAT_R32G32B32A32_SFLOAT; ad[na].offset = (ints >> i & 1) || (ints >> (16 + i) & 1) ? 16 : 0;
                need_const = 1; na++;
            }
        }
        if (need_const) {
            memset(&bd[nb], 0, sizeof bd[nb]);
            bd[nb].sType = VK_STRUCTURE_TYPE_VERTEX_INPUT_BINDING_DESCRIPTION_2_EXT; bd[nb].binding = nb; bd[nb].stride = 0; bd[nb].inputRate = VK_VERTEX_INPUT_RATE_INSTANCE; bd[nb].divisor = 1;
            for (uint32_t i = 0; i < na; i++) if (ad[i].binding == 16) ad[i].binding = nb;
            vb[nb] = R.zero; vo[nb] = 65536; bind_stream[nb] = 16; nb++;
        }
        if (use_vidc) {   /* snapshot for the next identical draw */
            memset(g_vid_vattr, 0, sizeof g_vid_vattr);
            for (int i = 0; i < na16; i++) g_vid_vattr[i] = R.vattr[i];
            memcpy(g_vid_vstream, R.vstream, sizeof g_vid_vstream);
            memcpy(g_vid_stream, bind_stream, sizeof bind_stream);
            memcpy(g_vid_bd, bd, sizeof bd[0] * nb); memcpy(g_vid_ad, ad, sizeof ad[0] * na);
            g_vid_nattr = (uint32_t)R.nattr; g_vid_ints = ints; g_vid_sints = sints; g_vid_nb = nb; g_vid_na = na; g_vid_supplied = supplied; g_vid_valid = 1;
        }
        }   /* else (cache miss: the descriptions were rebuilt above) */
        {   /* the same descriptions and buffers as the draw before, in this command buffer: not sent again.
             * SSBU_VK_VIDSPLIT (default on, =0: as before; =2: in-run A/B): the descriptions alone repeating is
             * enough to skip vkCmdSetVertexInputEXT (the only other caller clears g_vi_valid/vi_dirty, and the
             * guards above are the same ones the combined skip already used); the buffers are still bound. */
            static int vidsplit = -1;
            if (vidsplit < 0) { const char *e = getenv("SSBU_VK_VIDSPLIT"); vidsplit = e ? atoi(e) : 1; }
            const int use_split = vidsplit == 1 || (vidsplit == 2 && !((nvn_front_frame_next() / 300) & 1));
            const int vi_desc_same = fast && g_vi_valid && !R.vi_dirty && g_vi_cmd == R.cmd && g_vi_epoch == g_cmd_epoch && g_vi_nb == nb && g_vi_na == na &&
                                    !memcmp(g_vi_bd, bd, sizeof bd[0] * nb) && !memcmp(g_vi_ad, ad, sizeof ad[0] * na);
            const int vi_same = vi_desc_same &&
                                !memcmp(g_vi_vb, vb, sizeof vb[0] * nb) && !memcmp(g_vi_vo, vo, sizeof vo[0] * nb);
            if (!vi_same) {
                if (!D.has_vids) {                         /* MAC2 / V_novids: the layout is the pipeline's (vi_key); only the strides are given here */
                    VkDeviceSize vst[17];
                    for (uint32_t i = 0; i < nb; i++) vst[i] = bd[i].stride;
                    if (nb) vkCmdBindVertexBuffers2(R.cmd, 0, nb, vb, vo, NULL, vst);
                } else {
                    if (!use_split || !vi_desc_same) vkCmdSetVertexInputEXT(R.cmd, nb, bd, na, ad);
                    if (nb) vkCmdBindVertexBuffers(R.cmd, 0, nb, vb, vo);
                }
                memcpy(g_vi_bd, bd, sizeof bd[0] * nb); memcpy(g_vi_ad, ad, sizeof ad[0] * na);
                memcpy(g_vi_vb, vb, sizeof vb[0] * nb); memcpy(g_vi_vo, vo, sizeof vo[0] * nb);
                g_vi_nb = nb; g_vi_na = na; g_vi_cmd = R.cmd; g_vi_epoch = g_cmd_epoch; g_vi_valid = 1;
            }
            R.vi_dirty = 0;
        }
    }
    DPROF(4);
    /* 5. descriptors */
    {
        static VkWriteDescriptorSet w[220];
        static VkDescriptorBufferInfo bi[80];
        static VkDescriptorImageInfo ii[640];
        /* M4: buffers change with every draw: pushed into the command buffer (no set, no pool) when the device can; the
         * textures of a draw repeat: one set per distinct list (layout, views, samplers, image layouts) per command buffer */
        VkDescriptorSet sets[2] = {NULL, NULL};
        int nw = 0, ib = 0, it = 0;
        if (p->layout != g_fd_layout) g_fd_cmd = NULL;      /* set 0 is about to be given with another layout: set 1 may be disturbed */
        if (g_dprof > 0) {
            g_dprof_nb0[p->nb[0] == 0 ? 0 : p->nb[0] <= 16 ? 1 : p->nb[0] <= 32 ? 2 : 3]++;
            if (p->push0) g_dprof_push++; else if (p->nb[0]) g_dprof_set0++;
        }
        DPP_BEG();
        /* Set-0 cache, mirroring set 1's g_tset below: the same layout with the same buffer writes in this command
         * buffer reuses the set it was already given (bound again) instead of allocating a set and updating it
         * (~0.5 us a draw at stake; the writes repeat whenever a draw's buffers repeat, e.g. a shadow pass after
         * its colour pass). The whole write list is compared, so a hash collision only costs a miss, and a cached
         * set is never updated again. SSBU_VK_BSET0=0: allocate and update every draw, as before (=2: in-run A/B). */
        static int bset0 = -1;   /* =2: in-run A/B (on in even 300-frame windows) */
        if (bset0 < 0) { const char *e = getenv("SSBU_VK_BSET0"); bset0 = e ? atoi(e) : 1; }
        const int use_bset0 = bset0 == 1 || (bset0 == 2 && !((nvn_front_frame_next() / 300) & 1));
        /* SSBU_VK_BSET0FAST (default on, =0: rescan the stages' bitfields below, as before; =2: in-run A/B): bufs[] was
         * just built in exactly the cache build's order (per stage: cbufs, then ssbos), with bufs_bind recording each
         * entry's binding, so cur and the write list come from bufs[] directly instead of two more bitfield scans. */
        static int bset0fast = -1;
        if (bset0fast < 0) { const char *e = getenv("SSBU_VK_BSET0FAST"); bset0fast = e ? atoi(e) : 1; }
        const int use_fast0 = bset0fast == 1 || (bset0fast == 2 && !((nvn_front_frame_next() / 300) & 1));
        BufDesc cur[80];
        int ncur = 0, cached = 0;
        unsigned bslot = 2048;
        uint64_t bkey = 0xcbf29ce484222325ULL ^ (uint64_t)(uintptr_t)p->dl[0] * 0x9E3779B97F4A7C15ULL;
        if (use_bset0 && !p->push0 && p->nb[0]) {
            if (use_fast0) {
                for (int i = 0; i < nbuf; i++) {
                    BufRef *b = &bufs[i];
                    cur[i].buf = b->zero ? R.zero : b->buf; cur[i].off = b->zero ? 0 : b->off;
                    cur[i].range = b->zero ? 65536 : b->size; cur[i].binding = bufs_bind[i];
                    bkey ^= (uint64_t)cur[i].binding * 0x100000001B3ULL ^ (uint64_t)(uintptr_t)cur[i].buf * 0x9E3779B97F4A7C15ULL ^ cur[i].off * 0xC2B2AE3D27D4EB4FULL ^ cur[i].range * 0x165667B19E3779F9ULL;
                    bkey *= 0x100000001B3ULL; bkey ^= bkey >> 29;
                }
                ncur = nbuf;
            } else for (int s = 0; s < (fs ? 2 : 1); s++) {
                VStage *v = s ? fs : vs;
                for (unsigned n = 1; n < 34; n++) {
                    unsigned bit = n < 18 ? v->cbufs >> n & 1 : v->ssbos >> (n - 18) & 1;
                    if (!bit) continue;
                    if (ncur < 80) {
                        BufRef *b = &bufs[ncur];
                        cur[ncur].buf = b->zero ? R.zero : b->buf; cur[ncur].off = b->zero ? 0 : b->off;
                        cur[ncur].range = b->zero ? 65536 : b->size; cur[ncur].binding = 40u * (unsigned)s + (n < 18 ? n : 20 + n - 18);
                        bkey ^= (uint64_t)cur[ncur].binding * 0x100000001B3ULL ^ (uint64_t)(uintptr_t)cur[ncur].buf * 0x9E3779B97F4A7C15ULL ^ cur[ncur].off * 0xC2B2AE3D27D4EB4FULL ^ cur[ncur].range * 0x165667B19E3779F9ULL;
                        bkey *= 0x100000001B3ULL; bkey ^= bkey >> 29;
                    }
                    ncur++;
                }
            }
            if (!bkey) bkey = 1;
            if (ncur <= 80) {
                for (bslot = (unsigned)bkey & 2047; g_bset[R.cur][bslot].gen == g_tset_gen[R.cur] && g_bset[R.cur][bslot].key != bkey; bslot = (bslot + 1) & 2047) {}
                if (g_bset[R.cur][bslot].gen == g_tset_gen[R.cur] && g_bset[R.cur][bslot].key == bkey &&
                    (g_bset[R.cur][bslot].dl != p->dl[0] || g_bset[R.cur][bslot].n != ncur || !buf_desc_list_equal(&g_bset_list[R.cur][g_bset[R.cur][bslot].off], cur, ncur)))
                    bslot = 2048;      /* a collision: this draw gets a set of its own, uncached */
                else if (g_bset[R.cur][bslot].gen == g_tset_gen[R.cur]) { sets[0] = g_bset[R.cur][bslot].set; cached = 1; }
            }
        }
        if (!sets[0] && !p->push0 && p->nb[0]) sets[0] = set_alloc(p->dl[0]);
        DPP_ADD(DPP_DESC_S0ALLOC);
        DPP_BEG();
        if (cached) {
            DPP_ADD(DPP_DESC_S0WRITE);
            DPP_BEG();
            if (!(fast && g_b0_valid && g_b0_cmd == R.cmd && g_b0_epoch == g_cmd_epoch && g_b0_set == sets[0] && g_b0_dl == p->dl[0] && g_b0_layout == p->layout)) {
                vkCmdBindDescriptorSets(R.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->layout, 0, 1, &sets[0], 0, NULL);
                g_b0_set = sets[0]; g_b0_dl = p->dl[0]; g_b0_layout = p->layout; g_b0_cmd = R.cmd; g_b0_epoch = g_cmd_epoch; g_b0_valid = 1;
            }
            R.sets_reused++;
            DPP_ADD(DPP_DESC_S0SEND);
        } else {
        /* no memset of nb[0]+nb[1] writes (up to 194 entries under the universal layout, ~33 used): each entry is
         * fully initialised in the loop below */
        if (use_fast0) {
            for (int i = 0; i < nbuf; i++) {
                BufRef *b = &bufs[i];
                bi[i].buffer = b->zero ? R.zero : b->buf; bi[i].offset = b->zero ? 0 : b->off; bi[i].range = b->zero ? 65536 : b->size;
                w[nw].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[nw].pNext = NULL; w[nw].dstSet = sets[0]; w[nw].dstBinding = bufs_bind[i]; w[nw].dstArrayElement = 0; w[nw].descriptorCount = 1;
                w[nw].pImageInfo = NULL; w[nw].pTexelBufferView = NULL;
                w[nw].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w[nw].pBufferInfo = &bi[i]; nw++;
            }
            ib = nbuf;
        } else for (int s = 0; s < (fs ? 2 : 1); s++) {
            VStage *v = s ? fs : vs;
            for (unsigned n = 1; n < 34; n++) {
                unsigned bit = n < 18 ? v->cbufs >> n & 1 : v->ssbos >> (n - 18) & 1;
                if (!bit) continue;
                BufRef *b = &bufs[ib];
                bi[ib].buffer = b->zero ? R.zero : b->buf; bi[ib].offset = b->zero ? 0 : b->off; bi[ib].range = b->zero ? 65536 : b->size;
                w[nw].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[nw].pNext = NULL; w[nw].dstSet = sets[0]; w[nw].dstBinding = 40u * (unsigned)s + (n < 18 ? n : 20 + n - 18); w[nw].dstArrayElement = 0; w[nw].descriptorCount = 1;
                w[nw].pImageInfo = NULL; w[nw].pTexelBufferView = NULL;
                w[nw].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w[nw].pBufferInfo = &bi[ib]; nw++; ib++;
            }
        }
        DPP_ADD(DPP_DESC_S0WRITE);
        DPP_BEG();
        if (p->push0) { if (nw) vkCmdPushDescriptorSetKHR(R.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->layout, 0, (uint32_t)nw, w); g_b0_valid = 0; }
        else if (sets[0]) {
            vkUpdateDescriptorSets(V.device, (uint32_t)nw, w, 0, NULL); vkCmdBindDescriptorSets(R.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->layout, 0, 1, &sets[0], 0, NULL);
            g_b0_set = sets[0]; g_b0_dl = p->dl[0]; g_b0_layout = p->layout; g_b0_cmd = R.cmd; g_b0_epoch = g_cmd_epoch; g_b0_valid = 1;
            if (use_bset0 && bslot < 2048 && ncur <= 80 && g_bset_used[R.cur] < 1500 && g_bset_list_used[R.cur] + ncur <= (int)(sizeof g_bset_list[R.cur] / sizeof g_bset_list[R.cur][0])) {
                g_bset[R.cur][bslot].key = bkey; g_bset[R.cur][bslot].set = sets[0]; g_bset[R.cur][bslot].gen = g_tset_gen[R.cur]; g_bset[R.cur][bslot].dl = p->dl[0]; g_bset[R.cur][bslot].n = ncur; g_bset[R.cur][bslot].off = g_bset_list_used[R.cur];
                memcpy(&g_bset_list[R.cur][g_bset_list_used[R.cur]], cur, sizeof cur[0] * (size_t)ncur);
                g_bset_list_used[R.cur] += ncur; g_bset_used[R.cur]++;
            }
        }
        DPP_ADD(DPP_DESC_S0SEND);
        }
        DPP_BEG();
        if (p->nb[1] && fast && g_fd_set && g_fd_slot == R.cur && g_fd_gen == g_tset_gen[R.cur] && g_fd_dl == p->dl[1] && g_fd_vs == vs && g_fd_fs == fs && g_fd_n == g_ndtex &&
            tex_desc_list_equal(g_fd_list, g_dtex, g_ndtex)) {      /* the texture list of the draw before */
            if (g_fd_cmd != R.cmd) { vkCmdBindDescriptorSets(R.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->layout, 1, 1, &g_fd_set, 0, NULL); g_fd_cmd = R.cmd; g_fd_layout = p->layout; g_b1_set = g_fd_set; g_b1_layout = p->layout; g_b1_cmd = R.cmd; g_b1_epoch = g_cmd_epoch; g_b1_valid = 1; }
            R.sets_reused++;
        } else if (p->nb[1]) {
            uint64_t key = keymix(0xcbf29ce484222325ULL, (uint64_t)(uintptr_t)p->dl[1]);
            unsigned slot;
            if (p->dl[1] == g_udl[1]) for (int s = 0; s < (fs ? 2 : 1); s++) { VStage *v = s ? fs : vs; for (int i = 0; i < v->nsmp; i++) key = keymix(key, v->smp[i].binding); }      /* session 9: one layout for every pipeline: the binding numbers tell the lists apart */
            for (int i = 0; i < g_ndtex; i++) { key = keymix(key, (uint64_t)(uintptr_t)g_dtex[i].view); key = keymix(key, (uint64_t)(uintptr_t)g_dtex[i].smp); key = keymix(key, (uint64_t)g_dtex[i].layout); key = keymix(key, g_dtex[i].id); }
            if (!key) key = 1;
            for (slot = (unsigned)key & 4095; g_tset[R.cur][slot].gen == g_tset_gen[R.cur] && g_tset[R.cur][slot].key != key; slot = (slot + 1) & 4095) {}
            /* session 4: a hash hit is confirmed by comparing the whole list (layout, views, samplers, image layouts); a
             * different list with the same hash gets a set of its own and is counted */
            int hit = g_tset[R.cur][slot].gen == g_tset_gen[R.cur] && g_tset[R.cur][slot].key == key;
            if (hit && (g_tset[R.cur][slot].dl != p->dl[1] || g_tset[R.cur][slot].n != g_ndtex || !tex_desc_list_equal(&g_tset_list[R.cur][g_tset[R.cur][slot].off], g_dtex, g_ndtex))) { hit = 0; R.tset_collisions++; slot = 4096; }
            DPP_ADD(DPP_DESC_S1LOOK);
            DPP_BEG();
            if (hit) { sets[1] = g_tset[R.cur][slot].set; R.sets_reused++; }
            else {
                int n1 = 0;
                sets[1] = set_alloc(p->dl[1]);
                for (int s = 0; s < (fs ? 2 : 1); s++) {
                    VStage *v = s ? fs : vs;
                    for (int i = 0; i < v->nsmp; i++) {
                        ii[it].sampler = g_dtex[it].smp; ii[it].imageView = g_dtex[it].view; ii[it].imageLayout = g_dtex[it].layout;
                        memset(&w[n1], 0, sizeof w[n1]);
                        const int cnt = v->smp[i].unit >= 128 ? MX_BX : 1;      /* a TEX.B array: MX_BX slots */
                        for (int q = 1; q < cnt; q++) { ii[it + q].sampler = g_dtex[it + q].smp; ii[it + q].imageView = g_dtex[it + q].view; ii[it + q].imageLayout = g_dtex[it + q].layout; }
                        w[n1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[n1].dstSet = sets[1]; w[n1].dstBinding = v->smp[i].binding; w[n1].descriptorCount = (uint32_t)cnt;
                        w[n1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[n1].pImageInfo = &ii[it]; n1++; it += cnt;
                    }
                }
                vkUpdateDescriptorSets(V.device, (uint32_t)n1, w, 0, NULL);
                if (slot < 4096 && g_tset_used[R.cur] < 3000 && g_tset_list_used[R.cur] + g_ndtex <= (int)(sizeof g_tset_list[R.cur] / sizeof g_tset_list[R.cur][0])) {
                    g_tset[R.cur][slot].key = key; g_tset[R.cur][slot].set = sets[1]; g_tset[R.cur][slot].gen = g_tset_gen[R.cur]; g_tset[R.cur][slot].dl = p->dl[1]; g_tset[R.cur][slot].n = g_ndtex; g_tset[R.cur][slot].off = g_tset_list_used[R.cur];
                    memcpy(&g_tset_list[R.cur][g_tset_list_used[R.cur]], g_dtex, sizeof g_dtex[0] * (size_t)g_ndtex);
                    g_tset_list_used[R.cur] += g_ndtex; g_tset_used[R.cur]++;
                }
            }
            if (!(fast && g_b1_valid && g_b1_cmd == R.cmd && g_b1_epoch == g_cmd_epoch && g_b1_set == sets[1] && g_b1_layout == p->layout)) {   /* already bound in this command buffer (the g_b0 skip, for set 1) */
                vkCmdBindDescriptorSets(R.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->layout, 1, 1, &sets[1], 0, NULL);
                g_b1_set = sets[1]; g_b1_layout = p->layout; g_b1_cmd = R.cmd; g_b1_epoch = g_cmd_epoch; g_b1_valid = 1;
            }
            g_fd_set = sets[1]; g_fd_slot = R.cur; g_fd_gen = g_tset_gen[R.cur]; g_fd_dl = p->dl[1]; g_fd_vs = vs; g_fd_fs = fs; g_fd_n = g_ndtex; g_fd_cmd = R.cmd; g_fd_layout = p->layout;
            memcpy(g_fd_list, g_dtex, sizeof g_dtex[0] * (size_t)g_ndtex);
            DPP_ADD(DPP_DESC_S1SEND);
        }
    }
    DPROF(5);
    {   uint32_t pc[6] = {(uint32_t)R.alpha_func, 0, 0, 0, 0, 0};
        const int wpc = 24;                        /* always: mx_fcs is a vec2 at offset 16 for a wide stage (mx_translate.c) and every layout's range is 24; a narrow stage reads only its words */
        memcpy(&pc[1], &R.alpha_ref, 4); memcpy(&pc[2], &R.point_size, 4);
        if (RSX_ON) {                              /* track O: mx_fcs = game pixels per image pixel of this pass (fragment stages translated with screen_scale); points shrink with the image */
            float fcsx = R.pass_rs ? 1.0f / R.pass_sx : 1.0f, fcsy = R.pass_rs ? 1.0f / R.pass_sy : 1.0f, ps = R.pass_rs ? R.point_size * R.pass_sx : R.point_size;
            memcpy(&pc[2], &ps, 4);
            if (wide_on()) { memcpy(&pc[4], &fcsx, 4); memcpy(&pc[5], &fcsy, 4); }
            else memcpy(&pc[3], &fcsx, 4);
        }
        if (!wide_on()) {                          /* narrow: the vec2 mx_fcs (offset 16) and pc[3] as mx_wide stay sane even for a wide stage (live resize across a toggle; normally stages are picked by mode): a pass on an unscaled target reads 1.0, never 0 */
            float fcsx = R.pass_rs ? 1.0f / R.pass_sx : 1.0f, fcsy = R.pass_rs ? 1.0f / R.pass_sy : 1.0f;
            memcpy(&pc[4], &fcsx, 4); memcpy(&pc[5], &fcsy, 4);
            if (!RSX_ON) { float one = 1.0f; memcpy(&pc[3], &one, 4); }
        }
        if (wide_on()) {                           /* widescreen (nvn_gl.c's draw): the vertex squeeze on this pass's targets, negative when the draw samples a widened texture (a full-screen pass keeps the whole width) */
            float q = 1.0f;
            if (R.pass_rs && R.pass_sx > 0.0f) {
                q = R.pass_sy / R.pass_sx;
                if (R.depth.tex && !R.depth.tex->dead && R.ncol > 0) {
                    /* 3D scene pass (color+depth): the 3D projection is already widened (tomo.c), so no vertex squeeze.
                     * World-anchored layout sprites (NEW! store banners, Mii house icons) are drawn here as 2D quads whose
                     * positions come from that widened projection — squeezing them again shifts them toward the centre.
                     * Depth-only passes (shadow maps) keep the squeeze: their projection was not widened but their
                     * screen-class target may be, so the squeeze compensates the target width (removing it explodes shadows). */
                    q = 1.0f;
                } else if (q != 1.0f && fs) {
                    for (int i = 0; i < fs->nsmp; i++) {
                        unsigned u = fs->smp[i].unit; Tex *t = NULL; View vv; SamplerParams sp;
                        if (u >= 32 || !(nvn_front_handle(R.tpool, R.spool, R.nvn_tex[1][u], &t, &vv, &sp) & 1) || !t || t->dead || !t->vk) continue;
                        VTex *sv = (VTex *)t->vk;
                        if (sv->rs && sv->sx != sv->sy) { q = -q; break; }      /* (screen-class but not widened: sx == sy at scale 1... a scaled-only image has sx == sy too) */
                    }
                }
            }
            memcpy(&pc[3], &q, 4);
        }
        /* the same values on the same layout in this command buffer were already pushed: not sent again (SSBU_VK_PUSHSKIP=0: every draw, as before; =2: in-run A/B). Push state is per layout and survives binds and passes; the epoch guards command-buffer reuse. */
        static uint32_t pc_last[6]; static VkPipelineLayout pc_layout; static VkCommandBuffer pc_cmd; static uint64_t pc_epoch; static int pc_valid, pushskip = -1;
        if (pushskip < 0) { const char *e = getenv("SSBU_VK_PUSHSKIP"); pushskip = e ? atoi(e) : 1; }
        const int pskip = fast && (pushskip == 1 || (pushskip == 2 && !((nvn_front_frame_next() / 300) & 1))) && pc_valid && pc_cmd == R.cmd && pc_epoch == g_cmd_epoch && pc_layout == p->layout && !memcmp(pc_last, pc, (size_t)wpc);
        if (!pskip) {
            vkCmdPushConstants(R.cmd, p->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, (uint32_t)wpc, pc);
            memcpy(pc_last, pc, sizeof pc); pc_layout = p->layout; pc_cmd = R.cmd; pc_epoch = g_cmd_epoch; pc_valid = 1;
        }
    }
    if (g_dprof > 0) { dprof_mark(6); dprof_draw_done(); }
    return 1;
}

/* Live widescreen (nvn_gl.c nvn_wide_poll, at the end of a present; g_wide_k already switched by wide_apply): each
 * widened image is remade at the new width (vt_get2) and the picture the old image held is copied into it, centred
 * (the overlap only: a widening gains black side bands, a narrowing centre-crops), so the resize does not flash black;
 * the old image then goes to garbage, deleted once the copy has run. The descriptor memo and every set generation are
 * dropped with them, so no set naming a dropped view is handed out again; command buffers in flight keep the images
 * they name alive (garbage serial). */
void nvn_vk_wide_drop(void) {
    memset(g_rsm, 0, sizeof g_rsm);
    for (int i = 0; i < NSLOT; i++) g_tset_gen[i]++;
    g_b0_valid = g_b1_valid = 0;
    int n = 0;
    for (Tex *t = nvn_front_tex_first(); t; t = t->all_next) {
        VTex *old = t->vk;
        if (t->dead || !old || old->decode || t->b.samples > 1 || (t->b.target == 1 && t->b.depth > 1)) continue;
        if (!(((t->b.target == 1 || t->b.target == 5) && old->layers == 1) || t->b.target == 4)) continue;      /* vt_get2's widening gate, without RSX_ON: the new width must remake them either way */
        if (!rs_screen_class(t->b.width > 0 ? t->b.width : 1, t->b.height > 0 ? t->b.height : 1)) continue;
        if (rs_ui_native() && wintex_is(t)) continue;    /* kept native while the UI is native, as in vt_get2 */
        if (t->rt_tick) alias_handoff_vk(t);
        t->vk = NULL;
        for (int i = 0; i < 8; i++) if (R.col[i].tex == t) { pass_end(); R.col[i].tex = NULL; }
        if (R.depth.tex == t) { pass_end(); R.depth.tex = NULL; }
        VTex *nw = vt_get2(t, 0);                  /* made again at the new width */
        if (nw && nw != old && nw->fmt == old->fmt && nw->aspect == old->aspect && nw->samples == old->samples && (old->w != nw->w || old->h != nw->h)) {
            VkImageCopy rg;
            memset(&rg, 0, sizeof rg);
            rg.srcSubresource.aspectMask = rg.dstSubresource.aspectMask = old->aspect;
            rg.srcSubresource.layerCount = rg.dstSubresource.layerCount = (uint32_t)(old->is3d || nw->is3d ? 1 : old->layers < nw->layers ? old->layers : nw->layers);
            int cw = old->w < nw->w ? old->w : nw->w, ch = old->h < nw->h ? old->h : nw->h;
            rg.srcOffset.x = (old->w - cw) / 2; rg.dstOffset.x = (nw->w - cw) / 2;
            rg.srcOffset.y = (old->h - ch) / 2; rg.dstOffset.y = (nw->h - ch) / 2;
            rg.extent.width = (uint32_t)cw; rg.extent.height = (uint32_t)ch;
            rg.extent.depth = (uint32_t)(old->is3d ? old->d < nw->d ? old->d : nw->d : 1);
            pass_end(); cmd_begin();
            vt_layout(old, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); vt_layout(nw, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            vkCmdCopyImage(R.cmd, old->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, nw->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rg);
            nw->shadow_ok = 0;                     /* the destination's texels just changed */
        }
        garbage_add(old);
        n++;
    }
    printf("nvn_vk: widescreen resize: %d screen-sized targets remade at the new width, the picture carried over (Vulkan)\n", n);
}

/* the depth target repeats a colour subresource (the same (texture, level, layer) key the duplicate target test uses):
 * one storage cannot be a colour attachment and the depth attachment of the same render pass (an incomplete
 * framebuffer); the pass then has no depth attachment (the caller skips attaching it). */
static int depth_repeats_colour(const TargetRef *col, int ncol, const TargetRef *depth) {
    int dl, dlay;
    if (!depth || !depth->tex) return 0;
    dl = target_level(depth);
    dlay = (depth->view.set & 0x82) == 0x82 ? depth->view.lay0 : -1;
    for (int i = 0; i < ncol; i++) {
        if (!col[i].tex || col[i].tex != depth->tex) continue;
        if (target_level(&col[i]) != dl) continue;
        {   int lay = (col[i].view.set & 0x82) == 0x82 ? col[i].view.lay0 : -1;
            if (lay == dlay || lay < 0 || dlay < 0) return 1; }
    }
    return 0;
}
/* The pass formats of a target set as the pipeline key holds them (also used by the look-ahead of nvn_vk_m4.c on targets
 * that are not bound yet). Returns 0 when one of the images does not exist yet. */
static int pkey_targets_of(PKey *k, int ncol, const TargetRef *col, const TargetRef *depth) {
    int all = 1;
    k->ncolor = (uint8_t)ncol; k->samples = 1;
    for (int i = 0; i < ncol; i++) {
        if (!col[i].tex) continue;
        VTex *vt = col[i].tex->vk;
        int ex, dec;
        if (!vt) { all = 0; continue; }
        VkFormat f = vt->fmt;
        if ((col[i].view.set & 0x84) == 0x84 && col[i].view.format) { VkFormat f2 = tex_vkfmt(col[i].view.format, &ex, &dec); if (f2 && !ex && !dec) f = f2; }
        k->cfmt[i] = (int32_t)f; k->samples = (uint8_t)vt->samples;
    }
    if (depth->tex && !depth_repeats_colour(col, ncol, depth)) { VTex *vt = depth->tex->vk; if (!vt) all = 0; else { k->dfmt = (int32_t)vt->fmt; k->samples = (uint8_t)vt->samples; } }
    return all;
}
static void pkey_targets(PKey *k) {
    if (R.in_pass && R.pk_valid) {   /* computed once by pass_begin from the same target refs */
        k->ncolor = R.pk_ncolor; k->samples = R.pk_samples; k->dfmt = R.pk_dfmt; memcpy(k->cfmt, R.pk_cfmt, sizeof k->cfmt);
        return;
    }
    pkey_targets_of(k, R.ncol, R.col, &R.depth);
}
#if 0   /* session 3's form */
static void pkey_targets(PKey *k) {
    k->ncolor = (uint8_t)R.ncol; k->samples = 1;
    for (int i = 0; i < R.ncol; i++) if (R.col[i].tex && R.col[i].tex->vk) { VTex *vt = R.col[i].tex->vk; int ex, dec; VkFormat f = vt->fmt; if ((R.col[i].view.set & 0x84) == 0x84 && R.col[i].view.format) { VkFormat f2 = tex_vkfmt(R.col[i].view.format, &ex, &dec); if (f2 && !ex && !dec) f = f2; } k->cfmt[i] = (int32_t)f; k->samples = (uint8_t)vt->samples; }
    if (R.depth.tex && R.depth.tex->vk) { VTex *vt = R.depth.tex->vk; k->dfmt = (int32_t)vt->fmt; k->samples = (uint8_t)vt->samples; }
}
#endif
/* ClearDepthStencil with a stencil mask that is not all bits: Vulkan's clears have no mask, so one triangle over the
 * rectangle replaces the masked bits (no colour, no depth). The pass is active. */
static void stencil_clear_masked(uint32_t mask, uint32_t value, int sx, int sy, int sw, int sh) {
    static VStage *vs;
    PKey k;
    if (!vs) {
        vs = calloc(1, sizeof *vs);
        vs->id = ++g_vstage_ids; vs->ok = 1; vs->stage = -1;
        vs->mod = module_from_glsl(0, "#version 460\nvoid main() { gl_Position = vec4(vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2) * 2.0 - 1.0, 0.0, 1.0); }\n", "internal stencil clear", &g_spv_unused);
        if (!vs->mod) vkd_fail("the internal stencil-clear vertex shader does not compile");
        vs->next = g_vstage[0]; g_vstage[0] = vs;
    }
    memset(&k, 0, sizeof k);
    k.vs = vs->id; k.sample_mask = 0xffffffffu; k.topo_class = 2; k.poly = 2; k.logic = 3;
    pkey_targets(&k);
    Pipe *p = pipe_get(&k, vs, NULL);
    VkViewport vp = {0, 0, (float)R.pass_w, (float)R.pass_h, 0, 1};
    VkRect2D sc = {{sx, sy}, {(uint32_t)sw, (uint32_t)sh}};
    float zero4[4] = {0, 0, 0, 0};
    vkCmdBindPipeline(R.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p->p);
    if (D.has_eds3) {                              /* session 4: what the key held (no colour written, no blending, fill, every sample) is dynamic state now */
        VkBool32 en[8] = {0};
        VkColorBlendEquationEXT eq[8];
        VkColorComponentFlags wm[8] = {0};
        VkSampleMask all = 0xffffffffu;
        uint32_t n = V.props.limits.maxColorAttachments < 8 ? V.props.limits.maxColorAttachments : 8;
        for (int i = 0; i < 8; i++) { eq[i].srcColorBlendFactor = eq[i].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE; eq[i].dstColorBlendFactor = eq[i].dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO; eq[i].colorBlendOp = eq[i].alphaBlendOp = VK_BLEND_OP_ADD; }
        vkCmdSetColorBlendEnableEXT(R.cmd, 0, n, en); vkCmdSetColorBlendEquationEXT(R.cmd, 0, n, eq); vkCmdSetColorWriteMaskEXT(R.cmd, 0, n, wm);
        vkCmdSetPolygonModeEXT(R.cmd, VK_POLYGON_MODE_FILL); vkCmdSetAlphaToCoverageEnableEXT(R.cmd, VK_FALSE); vkCmdSetSampleMaskEXT(R.cmd, (VkSampleCountFlagBits)(k.samples ? k.samples : 1), &all);
        if (D.f2.features.depthClamp) vkCmdSetDepthClampEnableEXT(R.cmd, VK_FALSE);
        R.dyn3_dirty = 1;
    }
    vkCmdSetViewport(R.cmd, 0, 1, &vp); vkCmdSetScissor(R.cmd, 0, 1, &sc); vkCmdSetLineWidth(R.cmd, 1.0f); vkCmdSetDepthBias(R.cmd, 0, 0, 0); vkCmdSetBlendConstants(R.cmd, zero4);
    vkCmdSetStencilCompareMask(R.cmd, VK_STENCIL_FACE_FRONT_AND_BACK, 0xff); vkCmdSetStencilWriteMask(R.cmd, VK_STENCIL_FACE_FRONT_AND_BACK, mask); vkCmdSetStencilReference(R.cmd, VK_STENCIL_FACE_FRONT_AND_BACK, value);
    vkCmdSetCullMode(R.cmd, VK_CULL_MODE_NONE); vkCmdSetFrontFace(R.cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE); vkCmdSetPrimitiveTopology(R.cmd, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);
    vkCmdSetDepthTestEnable(R.cmd, VK_FALSE); vkCmdSetDepthWriteEnable(R.cmd, VK_FALSE); vkCmdSetDepthCompareOp(R.cmd, VK_COMPARE_OP_ALWAYS); vkCmdSetStencilTestEnable(R.cmd, VK_TRUE);
    vkCmdSetStencilOp(R.cmd, VK_STENCIL_FACE_FRONT_AND_BACK, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_REPLACE, VK_COMPARE_OP_ALWAYS);
    vkCmdSetDepthBiasEnable(R.cmd, VK_FALSE); vkCmdSetPrimitiveRestartEnable(R.cmd, VK_FALSE); vkCmdSetRasterizerDiscardEnable(R.cmd, VK_FALSE);
    if (D.has_vids)                                /* without it the pipeline has no vertex input (layout number 0 / an all-zero layout in the key) */
    vkCmdSetVertexInputEXT(R.cmd, 0, NULL, 0, NULL);
    vkCmdDraw(R.cmd, 3, 1, 0, 0);
    R.pipe_bound = NULL; R.dyn_dirty = 1; R.vi_dirty = 1; g_vi_valid = 0; g_b0_valid = 0; g_b1_valid = 0;   /* the vertex input and the bound pipeline are ours now */
}

/* ---------------------------------------------------------------- copies */
/* PR #31. The layout of the texels of a copy between a texture and the game's memory (region r: x, y, z, w, h, d). In the
 * game's memory a row of blocks starts every `pitch` bytes (the copy row stride, uncompressed formats; else rows are tight)
 * and a layer / slice every `ipitch` bytes (the copy image stride, only with a row stride; else tight). Vulkan's copy is
 * always given the texels PACKED TIGHT (bufferRowLength = bufferImageHeight = 0, always valid): when the game's strides are
 * not tight the rows are moved between that and the game's memory on the CPU, one row at a time, in order (a row stride
 * under the row's size makes the rows overlap, as the console's copy engine would presumably write them: not verified).
 * Before, the strides went into the copy (bufferRowLength = row stride / bytes per texel, bufferImageHeight = image stride /
 * row stride) and the buffer was sized from them. A 1024 x 1024 RGBA8 read-back with the strides of an earlier 320 x 360
 * copy still set (row stride 1280, image stride 460800) gave bufferRowLength 320, under the width (invalid in Vulkan), and
 * a buffer of 460800 bytes for a copy of about 4 MB: the read-back wrote past its buffer, and NVIDIA lost the device at the
 * next submission ("VK_ERROR_DEVICE_LOST", 2026-10-15, RTX 4060 Laptop). PR #14's per-command-buffer strides removed that
 * trigger; this removes the overrun for any stride. It also stops a padded read-back from writing the buffer's bytes into
 * the game's memory between the rows and after the last one, and a padded upload from reading whole padded images. */
typedef struct { uint64_t rowb, nrows, pitch, ipitch, size, span; int nz, direct; } CopyLayout;
static void copy_layout(const VTex *vt, const int *r, int64_t row_stride, int64_t image_stride, int nz, CopyLayout *L) {
    L->nz = nz > 0 ? nz : 1;
    L->rowb = ((uint64_t)(r[3] > 0 ? r[3] : 0) + vt->bw - 1) / vt->bw * vt->bpb; L->nrows = ((uint64_t)(r[4] > 0 ? r[4] : 0) + vt->bh - 1) / vt->bh;
    L->pitch = row_stride > 0 && vt->bw == 1 && vt->bpb ? (uint64_t)row_stride / vt->bpb * vt->bpb : L->rowb;      /* as GL_PACK_ROW_LENGTH = stride / bytes per texel */
    L->ipitch = image_stride > 0 && row_stride > 0 && vt->bw == 1 ? (uint64_t)image_stride / (uint64_t)row_stride * L->pitch : L->pitch * L->nrows;
    L->size = L->rowb * L->nrows * (uint64_t)L->nz;      /* the packed texels: what the Vulkan copy reads or writes */
    L->span = L->nrows ? (uint64_t)(L->nz - 1) * L->ipitch + (L->nrows - 1) * L->pitch + L->rowb : 0;      /* the bytes of the game's memory the region covers */
    L->direct = L->pitch == L->rowb && (L->nz == 1 || L->ipitch == L->rowb * L->nrows);
    if (vt->bw == 1 && row_stride > 0 && (L->pitch < L->rowb || (L->nz > 1 && image_stride > 0 && L->ipitch < L->pitch * L->nrows))) {      /* the image stride counts only with more than one slice */
        static int n;
        if (n++ < 10) printf("nvn_vk: a copy of a %d x %d x %d region (block size %d bytes) with row stride %lld and image stride %lld: smaller than the region; packed copy, laid out at those strides (before: an invalid copy that went past its buffer)\n",
                             r[3], r[4], L->nz, vt->bpb, (long long)row_stride, (long long)image_stride);
    } else if (!L->direct && L->size) {
        static int n;
        if (n++ < 3) printf("nvn_vk: a copy of a %d x %d x %d region (block size %d bytes) with padded strides (row %lld, image %lld): the rows are moved on the CPU, the Vulkan copy is packed\n",
                            r[3], r[4], L->nz, vt->bpb, (long long)row_stride, (long long)image_stride);
    }
}
/* CopyBufferToTexture and WriteTexels: texels from memory into a region of one level. The image is not synchronised
 * with the texture's own memory first (the OpenGL path does not either). */
static void write_region(Tex *t, const View *vp, const int *r, const void *data, int64_t row_stride, int64_t image_stride) {
    View v;
    memset(&v, 0, sizeof v);
    if (vp) v = *vp;
    VTex *vt = vt_get2(t, 0);
    t->cb_landed = 0; t->rb_landed = 0;
    if (vt->aspect != VK_IMAGE_ASPECT_COLOR_BIT || vt->decode || vt->expand) { nvn_vk_missing("CopyBufferToTexture / WriteTexels into a depth, ASTC-decoded or 3-component texture"); return; }
    int level = (v.set & 0x81) == 0x81 ? v.lvl0 : 0, layer = (v.set & 0x82) == 0x82 ? v.lay0 : 0, depth = r[5] > 0 ? r[5] : 1;
    if (t->b.target != 2 && t->b.target != 4 && t->b.target != 9 && t->b.target != 8) layer = 0; else if (t->b.target != 2) layer += r[2];
    /* the texels go into the stream ring packed tight (see copy_layout); only the slices the copy takes (one layer) */
    CopyLayout L;
    copy_layout(vt, r, row_stride, image_stride, vt->is3d ? depth : 1, &L);
    if (!L.size) { t->gpu_written = 1; t->uploaded = 1; return; }      /* an empty region: no zero-extent copy is recorded (invalid in Vulkan); the texture's flags as before */
    uint64_t off = ring_raw(L.direct ? data : NULL, L.size);      /* may submit what was recorded so far */
    if (!L.direct) {                               /* strides not tight: the rows are packed straight into the ring (no temporary) */
        uint8_t *dst = (uint8_t *)R.ring_mem.map + off;
        for (int z = 0; z < L.nz; z++) for (uint64_t y = 0; y < L.nrows; y++) memcpy(dst + (z * L.nrows + y) * L.rowb, (const uint8_t *)data + z * L.ipitch + y * L.pitch, (size_t)L.rowb);
    }
    pass_end(); cmd_begin();
    if (vt->rs) { rs_upload(vt, level, layer, off, 0, 0, r[0], r[1], r[3], r[4]); vt->shadow_ok = 0; t->gpu_written = 1; t->uploaded = 1; return; }      /* track O (packed data: tight); the upload stales a sampled copy (issue #41) */
    vt_layout(vt, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy c;
    memset(&c, 0, sizeof c);
    c.bufferOffset = off;
    c.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; c.imageSubresource.mipLevel = (uint32_t)level; c.imageSubresource.baseArrayLayer = vt->is3d ? 0 : (uint32_t)layer; c.imageSubresource.layerCount = 1;
    c.imageOffset.x = r[0]; c.imageOffset.y = r[1]; c.imageOffset.z = vt->is3d ? r[2] : 0;
    c.imageExtent.width = (uint32_t)r[3]; c.imageExtent.height = (uint32_t)r[4]; c.imageExtent.depth = (uint32_t)(vt->is3d ? depth : 1);
    CKPT_OP("copy into a texture (image, x, y, w)", vt->img, c.imageOffset.x, c.imageOffset.y, c.imageExtent.width);
    vkCmdCopyBufferToImage(R.cmd, R.ring, vt->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    vt->shadow_ok = 0;                   /* the region just changed: a sampled-while-bound copy is stale (issue #41) */
    t->gpu_written = 1; t->uploaded = 1;
}
static void copy_buf_tex(const Cmd *m) {
    Tex *t = P(m->a[1]);
    View v;
    int r[6];
    if (!t || t->dead || !m->a[0]) return;
    memcpy(&v, BLOB(m), sizeof v); memcpy(r, BLOB(m) + 24, 24);
    write_region(t, &v, r, P(m->a[0]), (int64_t)m->a[5], (int64_t)m->a[6]);     /* PR #14 (xtlg511): the strides of its own command buffer (nvn_gl.c cmd_copy_buf_tex) */
}
static void vk_write_texels(void *arg) {
    WriteJob *j = arg;
    if (V.alive && j->tex && !j->tex->dead) write_region(j->tex, j->has_view ? &j->view : NULL, j->region, j->data, j->row_stride, 0);
}
/* Session 5. CopyTextureToBuffer, ReadTexels, the movie maker's present: a region of one level to host memory, as the
 * OpenGL path's glGetTextureSubImage (tight rows, or the given row / image strides). Synchronous: the command buffer is
 * submitted and waited for (these calls are rare: album, replays, screenshots). Returns the bytes written, 0 when it stopped. */
static size_t read_region(Tex *t, const View *vp, const int *r, void *out, int64_t row_stride, int64_t image_stride) {
    VTex *vt = vt_get(t);
    if (vt->decode || vt->expand || vt->samples > 1) { nvn_vk_missing("ReadTexels / CopyTextureToBuffer of an ASTC-decoded, 3-component or multisample texture"); return 0; }
    if (vt->aspect == (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) { nvn_vk_missing("ReadTexels / CopyTextureToBuffer of a combined depth-stencil texture"); return 0; }
    int level = vp && (vp->set & 0x81) == 0x81 ? vp->lvl0 : 0, layer = vp && (vp->set & 0x82) == 0x82 ? vp->lay0 : 0, depth = r[5] > 0 ? r[5] : 1;
    CopyLayout L;                                  /* PR #31: the copy lands packed; its rows are laid out at the game's strides below */
    copy_layout(vt, r, row_stride, image_stride, depth, &L);
    uint64_t size = L.size;
    if (!size) return 0;
    VMem mem;
    VkBuffer buf = vbuf_new(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &mem);
    VkBufferImageCopy c;
    pass_end(); cmd_begin();
    VkImageLayout was = vt->layout;
    vt_layout(vt, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    memset(&c, 0, sizeof c);
    c.imageSubresource.aspectMask = vt->aspect; c.imageSubresource.mipLevel = (uint32_t)level; c.imageSubresource.baseArrayLayer = vt->is3d ? 0 : (uint32_t)(layer + r[2]); c.imageSubresource.layerCount = vt->is3d ? 1 : (uint32_t)depth;
    c.imageOffset.x = r[0]; c.imageOffset.y = r[1]; c.imageOffset.z = vt->is3d ? r[2] : 0;
    c.imageExtent.width = (uint32_t)r[3]; c.imageExtent.height = (uint32_t)r[4]; c.imageExtent.depth = (uint32_t)(vt->is3d ? depth : 1);
    if (vt->rs) {                                  /* track O: the game reads ITS rectangle: the image's part of it is blitted up to a temporary image of that size */
        int lw = lvl_(vt->w, level), lh = lvl_(vt->h, level);
        VkImageBlit b;
        if (r[3] <= 0 || r[4] <= 0 || !fmt_supported(vt->fmt, VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT)) {
            nvn_vk_missing("resolution scale: ReadTexels / CopyTextureToBuffer of a scaled texture whose format cannot be blitted");
            if (was != VK_IMAGE_LAYOUT_UNDEFINED) vt_layout(vt, was);
            vkDestroyBuffer(V.device, buf, NULL); vmem_free(mem);
            return 0;
        }
        VTex *tmp = rs_temp(vt, r[3], r[4]);
        memset(&b, 0, sizeof b);
        b.srcSubresource.aspectMask = vt->aspect; b.srcSubresource.mipLevel = (uint32_t)level; b.srcSubresource.baseArrayLayer = (uint32_t)(layer + r[2]); b.srcSubresource.layerCount = 1;
        b.dstSubresource.aspectMask = vt->aspect; b.dstSubresource.layerCount = 1;
        b.srcOffsets[0].x = rs_edge(r[0], vt->sx, lw); b.srcOffsets[0].y = rs_edge(r[1], vt->sy, lh); b.srcOffsets[1].x = rs_edge(r[0] + r[3], vt->sx, lw); b.srcOffsets[1].y = rs_edge(r[1] + r[4], vt->sy, lh); b.srcOffsets[1].z = 1;
        if (b.srcOffsets[1].x <= b.srcOffsets[0].x) b.srcOffsets[1].x = b.srcOffsets[0].x + 1; if (b.srcOffsets[1].y <= b.srcOffsets[0].y) b.srcOffsets[1].y = b.srcOffsets[0].y + 1;
        if (b.srcOffsets[1].x > lw) { b.srcOffsets[0].x = lw - 1; b.srcOffsets[1].x = lw; } if (b.srcOffsets[1].y > lh) { b.srcOffsets[0].y = lh - 1; b.srcOffsets[1].y = lh; }
        b.dstOffsets[1].x = r[3]; b.dstOffsets[1].y = r[4]; b.dstOffsets[1].z = 1;
        vt_layout(tmp, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdBlitImage(R.cmd, vt->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, tmp->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, rs_filter(vt));
        vt_layout(tmp, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        c.imageSubresource.mipLevel = 0; c.imageSubresource.baseArrayLayer = 0; c.imageSubresource.layerCount = 1; c.imageOffset.x = c.imageOffset.y = c.imageOffset.z = 0;
        vkCmdCopyImageToBuffer(R.cmd, tmp->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &c);
        g_rs_down++;
    } else {
        CKPT_OP("read back of a texture (image, w, h, layers)", vt->img, c.imageExtent.width, c.imageExtent.height, depth);
        vkCmdCopyImageToBuffer(R.cmd, vt->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &c);
    }
    if (was != VK_IMAGE_LAYOUT_UNDEFINED) vt_layout(vt, was);
    cmd_wait_all();
    if (L.direct) memcpy(out, mem.map, (size_t)size);
    else for (int z = 0; z < L.nz; z++) for (uint64_t y = 0; y < L.nrows; y++) memcpy((uint8_t *)out + z * L.ipitch + y * L.pitch, (const uint8_t *)mem.map + (z * L.nrows + y) * L.rowb, (size_t)L.rowb);      /* only the texel rows: the gaps between them stay the game's */
    vkDestroyBuffer(V.device, buf, NULL); vmem_free(mem);
    R.readbacks++;
    return (size_t)L.span;                         /* the bytes of the game's memory written (callers test it for 0 only) */
}
/* Textures in memory the CPU reads, drawn or copied into by the GPU (the face paint's canvas and its BC1 copy, issue #12):
 * what the GPU wrote goes back to guest memory (nvn_gl.c tex_copy_back / rt_copy_back; the front end lands it, swizzled).
 * Synchronous here: a read-back and a wait, at the end of the batch that drew into one, or at once after a copy into one.
 * TOMO_COPYBACK=0: off. */
static struct { Tex *t; int level; } g_cpurt[32];
static int g_cpurt_n;
static LONG64 g_copybacks;
static int copyback_on(void) { static int on = -1; if (on < 0) { const char *e = getenv("TOMO_COPYBACK"); on = !(e && e[0] == '0'); } return on; }
/* issue #50: TOMO_COPYLOG=1 (as on the GL side) makes the otherwise silent copy-back skips speak: the island's
 * GPU cursor-pick textures land (or not) through vk_copy_back, and a gate there left the game reading zeros
 * ("clicks seen, nothing under the cursor") with nothing in the log. */
static int vk_copylog(void) { static int on = -1; if (on < 0) on = getenv("TOMO_COPYLOG") != NULL; return on; }
static void el_cancel(const Tex *t) { for (int i = 0; i < EL_TEX; i++) if (g_el_tx[i].t == t) g_el_tx[i].t = NULL; }
static void el_target(Tex *t) {                    /* t is about to be drawn into */
    t->rb_landed = 0; if (t->mem) el_written((uint64_t)(uintptr_t)t->mem, t->storage);
    if (!el_on() || !copyback_on() || !t->cpu_read || !t->mem || !el_known((uint64_t)(uintptr_t)t->mem, t->storage)) return;
    for (int i = 0; i < g_el_npend; i++) if (g_el_pend[i] == t) return;
    if (g_el_npend < 4) g_el_pend[g_el_npend++] = t;
}
static void el_record(void) {                      /* the pass has ended: what it drew goes to host memory, in this command buffer */
    int n = g_el_npend;
    Tex *list[4];
    memcpy(list, g_el_pend, sizeof list); g_el_npend = 0;
    for (int k = 0; k < n; k++) {
        Tex *t = list[k];
        VTex *vt = t->dead ? NULL : t->vk;
        if (!vt || vt->decode || vt->expand || vt->samples > 1 || vt->rs || vt->is3d || vt->layers != 1 || vt->levels != 1 || vt->aspect != VK_IMAGE_ASPECT_COLOR_BIT || t->b.packaged || (t->b.flags & 0x10)) continue;
        int r[6] = {0, 0, 0, t->b.width, t->b.height, 1}, at = -1;
        CopyLayout L;
        copy_layout(vt, r, 0, 0, 1, &L);
        if (!L.size || !L.direct || L.size > (256u << 10)) continue;
        el_cancel(t);                              /* an older copy of it must not land over this one */
        for (int i = 0; i < EL_TEX && at < 0; i++) if (!g_el_tx[i].t && g_el_tx[i].serial <= R.done) at = i;
        if (at < 0) continue;
        if (g_el_tx[at].cap < L.size) {
            if (g_el_tx[at].buf) { vkDestroyBuffer(V.device, g_el_tx[at].buf, NULL); vmem_free(g_el_tx[at].mem); }
            g_el_tx[at].cap = (L.size + 65535) & ~(uint64_t)65535;
            g_el_tx[at].buf = vbuf_new(g_el_tx[at].cap, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &g_el_tx[at].mem);
        }
        cmd_begin();
        VkImageLayout was = vt->layout;
        vt_layout(vt, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkBufferImageCopy c;
        memset(&c, 0, sizeof c);
        c.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; c.imageSubresource.layerCount = 1; c.imageExtent.width = (uint32_t)r[3]; c.imageExtent.height = (uint32_t)r[4]; c.imageExtent.depth = 1;
        vkCmdCopyImageToBuffer(R.cmd, vt->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_el_tx[at].buf, 1, &c);
        VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(R.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
        if (was != VK_IMAGE_LAYOUT_UNDEFINED) vt_layout(vt, was);
        g_el_tx[at].t = t; g_el_tx[at].vt = vt; g_el_tx[at].serial = R.serial + 1;      /* the number this command buffer gets at its submission */
    }
}
static void el_land(void) {                        /* between batches: everything the GPU has finished; never waits */
    if (!el_on() || !V.alive) return;
    int open = 0;
    for (int i = 0; i < EL_TEX; i++) if (g_el_tx[i].t && g_el_tx[i].serial > R.done) open = 1;
    if (open) for (int i = 0; i < NSLOT; i++) if (R.slot[i].pending && vkGetFenceStatus(V.device, R.slot[i].fence) == VK_SUCCESS) slot_wait(&R.slot[i]);
    for (int i = 0; i < EL_TEX; i++) {
        Tex *t = g_el_tx[i].t;
        if (!t || g_el_tx[i].serial > R.done) continue;
        g_el_tx[i].t = NULL;
        if (t->dead || t->vk != g_el_tx[i].vt) continue;
        if (nvn_front_tex_land(t, 0, 0, g_el_tx[i].mem.map)) { nvn_front_ww_note((uint64_t)(uintptr_t)t->mem, t->storage); t->rb_landed = 1; el_mark((uint64_t)(uintptr_t)t->mem, t->storage); g_el_tex++; }
    }
    cb_land_known();
}
static void vk_copy_back(Tex *t, int level) {
    if (t) el_cancel(t);                           /* what is copied now is as new or newer */
    VTex *vt = t && !t->dead ? t->vk : NULL;
    if (!copyback_on() || !vt || !t->mem || t->b.packaged || level < 0 || level >= vt->levels) {
        if (vk_copylog() && t && (t->cpu_read || t->gpu_written))
            printf("vk-copyback: skip %dx%d format 0x%x level %d flags 0x%x: %s\n", t->b.width, t->b.height, t->b.format, level, t->b.flags,
                   !copyback_on() ? "TOMO_COPYBACK=0" : !vt ? "no vk image" : !t->mem ? "no guest memory" : t->b.packaged ? "packaged" : "level out of range");
        return;
    }
    /* Only compute writes overlapping this texture need to be landed. The old full cb_sync
     * made every texture readback wait for unrelated compute buffers too (the island does
     * these reads repeatedly for cursor picking). */
    CB_WHY(CBW_TEX, (uint64_t)(uintptr_t)t->mem, t->storage);
    cb_cpu_access((uint64_t)(uintptr_t)t->mem, t->storage, 1, CBW_TEX);
    if (vt && vt->decode == 2) {                   /* no BC textures on the GPU: the blocks the GPU wrote, kept in bk */
        uint64_t n, off;
        if (!(vt->bk_ok >> level & 1)) {
            static int nlog; if (nlog++ < 5) printf("nvn_vk: texture %dx%d format 0x%x level %d (memory the CPU reads): no blocks the GPU wrote are kept; not written back\n", t->b.width, t->b.height, t->b.format, level);
            return;
        }
        off = bk_level(vt, level, &n);
        pass_end(); cmd_wait_all(); cmd_begin();
        if (nvn_front_tex_land(t, level, 0, (const uint8_t *)vt->bk_mem.map + off)) g_copybacks++;
        return;
    }
    if (vt->decode || vt->expand || vt->samples > 1 || (t->b.flags & 0x10)) {
        if (vk_copylog())   /* issue #50: the silent gate -- say which property kept the GPU's texels from guest memory */
            printf("vk-copyback: skip %dx%d format 0x%x level %d flags 0x%x samples %d: %s\n", t->b.width, t->b.height, t->b.format, level, t->b.flags, vt->samples,
                   vt->decode ? "decoded on the GPU" : vt->expand ? "expanded on the GPU" : vt->samples > 1 ? "multisampled" : "linear (flags & 0x10)");
        return;
    }
    int w = lvl_(t->b.width, level), h = lvl_(t->b.height, level), d = vt->is3d ? lvl_(t->b.depth > 0 ? t->b.depth : 1, level) : 1;
    size_t cap = (size_t)w * h * d * 16 + 4096;      /* at most 16 bytes a texel (RGBA32F; a 4x4 block of 16 bytes is less) */
    uint8_t *buf = malloc(cap);
    if (!buf) return;
    for (int layer = 0; layer < (vt->is3d ? 1 : vt->layers); layer++) {
        View v;
        int r[6] = {0, 0, 0, w, h, d};
        memset(&v, 0, sizeof v); v.set = 0x83; v.lvl0 = level; v.lay0 = layer;
        if (read_region(t, &v, r, buf, 0, 0)) { if (nvn_front_tex_land(t, level, layer, buf)) g_copybacks++; else if (vk_copylog()) printf("vk-copyback: tex_land refused %dx%d format 0x%x level %d layer %d\n", t->b.width, t->b.height, t->b.format, level, layer); }
        else if (vk_copylog()) printf("vk-copyback: read_region failed %dx%d format 0x%x level %d layer %d\n", t->b.width, t->b.height, t->b.format, level, layer);
    }
    free(buf);
    {   static int nlog; if (nlog++ < 5) printf("nvn_vk: what the GPU wrote into texture %dx%d format 0x%x level %d (memory the CPU reads) goes back to guest memory\n", t->b.width, t->b.height, t->b.format, level); }
}
static void rt_copy_back_vk(void) {
    for (int i = 0; i < g_cpurt_n; i++) if (!g_cpurt[i].t->dead && !g_cpurt[i].t->game_inval) vk_copy_back(g_cpurt[i].t, g_cpurt[i].level);
    g_cpurt_n = 0;
}
static void rt_note_cpu_read_vk(Tex *t, int level) {     /* a colour target of this batch in memory the CPU reads: back at the batch's end */
    if (!t->cpu_read || t->game_inval || !nvn_front_rt_cpu_format(t->b.format)) return;
    for (int i = 0; i < g_cpurt_n; i++) if (g_cpurt[i].t == t && g_cpurt[i].level == level) return;
    if (g_cpurt_n == 32) rt_copy_back_vk();
    g_cpurt[g_cpurt_n].t = t; g_cpurt[g_cpurt_n++].level = level;
}
static void vk_read_texels(void *arg) {
    ReadJob *j = arg;
    if (!V.alive || !j->tex || j->tex->dead) return;
    if (j->to_pool) {
        if (j->tex->gpu_written) {
            int level = j->has_view && (j->view.set & 0x81) == 0x81 ? j->view.lvl0 : 0;
            vk_copy_back(j->tex, level);
        }
        return;
    }
    CB_WHY(CBW_TEX, 0, 0); cb_sync();
    read_region(j->tex, j->has_view ? &j->view : NULL, j->region, j->out, j->row_stride, j->image_stride);
}
void nvn_vk_memory_invalidate(void *arg) {
    const Range *range = arg;
    if (!V.alive || !range || !range->addr || !range->size) return;
    cb_cpu_access(range->addr, range->size, 1, CBW_TEX);
    size_t n = 0;
    Tex **overlap = nvn_front_tex_overlaps(range->addr, range->size, &n);
    if (n == SIZE_MAX) {                         /* the small overlap-list allocation failed: preserve correctness with the slow walk */
        uint64_t end = range->size > UINT64_MAX - range->addr ? UINT64_MAX : range->addr + range->size;
        for (Tex *t = nvn_front_tex_first(); t; t = t->all_next) {
            uint64_t begin = (uint64_t)(uintptr_t)t->mem;
            if (!t->mem || !t->storage || begin >= end || begin + t->storage <= range->addr) continue;
            if (!t->dead && t->gpu_written && t->vk && !t->b.packaged) {
                vk_copy_back(t, 0);
                if (range->addr <= begin && begin + t->storage <= end) t->game_inval = 1;
            }
        }
        return;
    }
    uint64_t end = range->size > UINT64_MAX - range->addr ? UINT64_MAX : range->addr + range->size;
    LONG64 landed0 = g_copybacks; int skipped = 0;
    for (size_t i = 0; i < n; i++) {
        Tex *t = overlap[i];
        uint64_t begin = (uint64_t)(uintptr_t)t->mem;
        if (t->dead || !t->cpu_read || !t->gpu_written || t->b.packaged || !t->vk) {
            skipped++;
            if (vk_copylog()) printf("vk-invalidate: skip overlap %dx%dx%d format 0x%x flags 0x%x target %d levels %d mem %p storage %llx: %s\n",
                                     t->b.width, t->b.height, t->b.depth, t->b.format, t->b.flags, t->b.target, t->glevels, (void *)t->mem, (unsigned long long)t->storage,
                                     t->dead ? "dead" : !t->cpu_read ? "CPU cannot read this pool" : !t->gpu_written ? "not gpu_written" : t->b.packaged ? "packaged" : "no vk image");
            continue;
        }
        vk_copy_back(t, 0);
        if (vk_copylog()) printf("vk-invalidate: copy-back %dx%dx%d format 0x%x flags 0x%x target %d mem %p storage %llx\n",
                                 t->b.width, t->b.height, t->b.depth, t->b.format, t->b.flags, t->b.target, (void *)t->mem, (unsigned long long)t->storage);
        if (range->addr <= begin && begin + t->storage <= end) t->game_inval = 1;
    }
    if (vk_copylog()) printf("vk-invalidate: %llx+%llx, %lld texture level(s) written back, %d overlap(s) skipped before copy-back, %zu overlap(s) in all\n",
                             (unsigned long long)range->addr, (unsigned long long)range->size, (long long)(g_copybacks - landed0), skipped, n);
}
int nvn_vk_el_check(uint64_t addr, uint64_t size) {      /* any thread: this read was spared its wait by an early landing */
    if (el_on() != 3) return 0;
    for (int i = 0; i < EL_RANGES; i++) if ((uint64_t)g_el_range[i].addr == addr && (uint64_t)g_el_range[i].size == size) { g_el_range[i].seen = g_el_range[i].writes; return InterlockedExchange(&g_el_range[i].landed, 0) != 0; }
    return 0;
}
void nvn_vk_el_compare(void *arg) {
    const Range *r = arg;
    static LONG64 n, bad, skipped;
    for (int i = 0; i < EL_RANGES; i++) if ((uint64_t)g_el_range[i].addr == r->addr && (uint64_t)g_el_range[i].size == r->size && g_el_range[i].writes != g_el_range[i].seen) { skipped++; return; }      /* a batch queued before this job wrote it again: a newer result, not the one that was read */
    if (!V.alive || r->size > (256u << 10) || !el_known(r->addr, r->size)) return;
    uint8_t *was = malloc((size_t)r->size);
    if (!was) return;
    memcpy(was, P(r->addr), (size_t)r->size);
    nvn_vk_memory_invalidate(arg);
    n++;
    if (memcmp(was, P(r->addr), (size_t)r->size)) { if (bad++ < 20) printf("SSBU_VK_EARLYLAND=check: frame %lld range %llx+%llu: the early result differs from the old path's\n", (long long)nvn_front_frame_next(), (unsigned long long)r->addr, (unsigned long long)r->size); }
    if (n % 200 == 0) printf("SSBU_VK_EARLYLAND=check: %lld early results read, %lld of them different from the old path's; %lld not comparable (written again meanwhile)\n", (long long)n, (long long)bad, (long long)skipped);
    free(was);
}
int album_movie_push_frame(const uint8_t *rgba, int w, int h, int stride, int bottom_up);      /* nnalbum.c, as nvn_gl.c job_present_movie */
static void vk_present_movie(void *arg) {
    PresentJob *j = arg;
    Tex *t = j->win && j->index >= 0 && j->index < j->win->count ? j->win->tex[j->index] : NULL;
    if (!V.alive || !t || t->dead || t->b.width <= 0 || t->b.height <= 0) return;
    VTex *vt = vt_get(t);
    int w = vt->rs ? t->b.width : vt->w, h = vt->rs ? t->b.height : vt->h, r[6] = {0, 0, 0, w, h, 1}, bgr = vt->fmt == VK_FORMAT_B8G8R8A8_UNORM || vt->fmt == VK_FORMAT_B8G8R8A8_SRGB;      /* track O: read_region takes the game's rectangle */
    if (vt->bpb != 4 || vt->aspect != VK_IMAGE_ASPECT_COLOR_BIT) { nvn_vk_missing("nvnQueuePresentTexture to the movie maker's window with a window texture that is not 8-bit RGBA"); return; }
    uint8_t *px = malloc((size_t)w * h * 4);
    if (!px) return;
    if (read_region(t, NULL, r, px, 0, 0)) {
        if (bgr) for (size_t i = 0; i < (size_t)w * h; i++) { uint8_t b = px[i * 4]; px[i * 4] = px[i * 4 + 2]; px[i * 4 + 2] = b; }
        album_movie_push_frame(px, w, h, w * 4, 0);
    }
    free(px);
}
static void blit_tex(Tex *s, const View *sv, const int *sr, Tex *d, const View *dv, const int *dr, int linear) {
    if (s->alias_from) { vt_get(s); alias_refresh_vk(s, 0); }
    VTex *vs = vt_get(s), *vd = vt_get(d);
    if (bdlog_on() && (bd_tex(d) || bd_tex(s))) printf("bdlog: frame %lld blit src %llx fmt0x%x %dx%d mem %p -> dst %llx fmt0x%x %dx%d mem %p rect_s %d,%d,%d,%d rect_d %d,%d,%d,%d lin %d\n", (long long)nvn_front_frame_next(), (unsigned long long)s->guest, (int)s->b.format, s->b.width, s->b.height, (void *)s->mem, (unsigned long long)d->guest, (int)d->b.format, d->b.width, d->b.height, (void *)d->mem, sr[0], sr[1], sr[3], sr[4], dr[0], dr[1], dr[3], dr[4], linear);
    VkImageBlit b;
    d->gpu_written = 1; d->cb_landed = 0; d->rb_landed = 0; el_cancel(d);
    vd->shadow_ok = 0;                     /* the copy sampled while bound (colour_copy_on) no longer matches this texture (issue #41) */
    const int same = vs == vd;                     /* a copy inside one texture (another level or layer): both ends in the GENERAL layout */
    const VkImageLayout sl = same ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dl = same ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    pass_end(); cmd_begin();
    if (same) vt_layout_rw(vs, sl); else { vt_layout(vs, sl); vt_layout(vd, dl); }
    memset(&b, 0, sizeof b);
    b.srcSubresource.aspectMask = vs->aspect; b.srcSubresource.mipLevel = sv && (sv->set & 0x81) == 0x81 ? (uint32_t)sv->lvl0 : 0; b.srcSubresource.baseArrayLayer = sv && (sv->set & 0x82) == 0x82 && !vs->is3d ? (uint32_t)sv->lay0 : 0; b.srcSubresource.layerCount = 1;
    b.dstSubresource.aspectMask = vd->aspect; b.dstSubresource.mipLevel = dv && (dv->set & 0x81) == 0x81 ? (uint32_t)dv->lvl0 : 0; b.dstSubresource.baseArrayLayer = dv && (dv->set & 0x82) == 0x82 && !vd->is3d ? (uint32_t)dv->lay0 : 0; b.dstSubresource.layerCount = 1;
    b.srcOffsets[0].x = sr[0]; b.srcOffsets[0].y = sr[1]; b.srcOffsets[1].x = sr[0] + sr[3]; b.srcOffsets[1].y = sr[1] + sr[4]; b.srcOffsets[1].z = 1;
    b.dstOffsets[0].x = dr[0]; b.dstOffsets[0].y = dr[1]; b.dstOffsets[1].x = dr[0] + dr[3]; b.dstOffsets[1].y = dr[1] + dr[4]; b.dstOffsets[1].z = 1;
    int rs_sw = sr[3], rs_sh = sr[4], rs_dw = dr[3], rs_dh = dr[4];
    if (vs->rs || vd->rs) {                        /* track O: the game's rectangles on the scaled images */
        if (vs->rs) {
            int lw = lvl_(vs->w, (int)b.srcSubresource.mipLevel), lh = lvl_(vs->h, (int)b.srcSubresource.mipLevel);
            b.srcOffsets[0].x = rs_edge(sr[0], vs->sx, lw); b.srcOffsets[0].y = rs_edge(sr[1], vs->sy, lh); b.srcOffsets[1].x = rs_edge(sr[0] + sr[3], vs->sx, lw); b.srcOffsets[1].y = rs_edge(sr[1] + sr[4], vs->sy, lh);
            rs_sw = b.srcOffsets[1].x - b.srcOffsets[0].x; rs_sh = b.srcOffsets[1].y - b.srcOffsets[0].y;
        }
        if (vd->rs) {
            int lw = lvl_(vd->w, (int)b.dstSubresource.mipLevel), lh = lvl_(vd->h, (int)b.dstSubresource.mipLevel);
            b.dstOffsets[0].x = rs_edge(dr[0], vd->sx, lw); b.dstOffsets[0].y = rs_edge(dr[1], vd->sy, lh); b.dstOffsets[1].x = rs_edge(dr[0] + dr[3], vd->sx, lw); b.dstOffsets[1].y = rs_edge(dr[1] + dr[4], vd->sy, lh);
            rs_dw = b.dstOffsets[1].x - b.dstOffsets[0].x; rs_dh = b.dstOffsets[1].y - b.dstOffsets[0].y;
        }
        if (!rs_sw || !rs_sh || !rs_dw || !rs_dh) return;
        g_rs_blits++;
    }
    if (vs->aspect != vd->aspect) { nvn_vk_missing("CopyTextureToTexture between a colour and a depth format"); return; }
    if (vs->samples > 1 && vd->samples == 1 && vs->aspect == VK_IMAGE_ASPECT_COLOR_BIT && rs_sw == rs_dw && rs_sh == rs_dh) {
        VkImageResolve rv;
        memset(&rv, 0, sizeof rv);
        rv.srcSubresource = b.srcSubresource; rv.dstSubresource = b.dstSubresource; rv.srcOffset = b.srcOffsets[0]; rv.dstOffset = b.dstOffsets[0];
        rv.extent.width = (uint32_t)rs_sw; rv.extent.height = (uint32_t)rs_sh; rv.extent.depth = 1;
        CKPT_OP("resolve (destination image, w, h)", vd->img, rv.extent.width, rv.extent.height, 0);
        vkCmdResolveImage(R.cmd, vs->img, sl, vd->img, dl, 1, &rv);
        return;
    }
    if ((vs->bw > 1 || vs->bh > 1 || vd->bw > 1 || vd->bh > 1) && vs->bpb == vd->bpb && rs_sw == rs_dw && rs_sh == rs_dh && rs_sw > 0 && rs_sh > 0) {
        /* block-compressed (the face paint's BC1, issue #12): a blit cannot take them (it left the copy empty, and the face
         * paint was saved black); copied as blocks, as OpenGL's glCopyImageSubData does (d083233), same size and block size */
        VkImageCopy c;
        memset(&c, 0, sizeof c);
        c.srcSubresource = b.srcSubresource; c.dstSubresource = b.dstSubresource;
        c.srcOffset = b.srcOffsets[0]; c.dstOffset = b.dstOffsets[0];
        c.extent.width = (uint32_t)rs_sw; c.extent.height = (uint32_t)rs_sh; c.extent.depth = 1;
        CKPT_OP("block copy (destination image, w, h)", vd->img, c.extent.width, c.extent.height, 0);
        vkCmdCopyImage(R.cmd, vs->img, sl, vd->img, dl, 1, &c);
        return;
    }
    if (vs->samples > 1 || vd->samples > 1) { nvn_vk_missing("a scaled or depth copy of a multisample texture"); return; }
    /* glBlitFramebuffer with FRAMEBUFFER_SRGB off copies the stored values; vkCmdBlitImage converts between an sRGB and a
     * linear format. Same class on both sides = the same values. */
    CKPT_OP("blit (destination image, x1, y1)", vd->img, b.dstOffsets[1].x, b.dstOffsets[1].y, 0);
    vkCmdBlitImage(R.cmd, vs->img, sl, vd->img, dl, 1, &b, linear && vs->aspect == VK_IMAGE_ASPECT_COLOR_BIT ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
}

/* ---------------------------------------------------------------- replay */
/* Round 17, TEST ONLY (nvn_dt.h, SSBU_DRAWTAG=1 with SSBU_SHOT_FIGHT): the draws of the tagged game frame. "DT vk" = the
 * same line the OpenGL back end prints (command data, hashes of guest memory); "DTV" = what THIS back end bound: the hash
 * of the bytes in the Vulkan buffer at the bound offset when the draw was recorded (ring = the stream ring's copy; cb = a
 * compute buffer, whose content at that moment is not what the GPU will read), and the state values set for the draw. */
#include "nvn_dt.h"
int nvn_front_draw_tag(void); int nvn_front_draw_tag_next(void); void nvn_front_draw_tag_clear(void);      /* nvn_gl.c */
static uint64_t g_dt_voff[16];
static VkBuffer g_dt_vb[16];
static void *dt_host(uint64_t a) { return P(a); }
static const uint8_t *dt_map(VkBuffer b) { if (b == R.ring) return R.ring_mem.map; for (int i = 0; i < 256; i++) if (g_cb[i].state && g_cb[i].buf == b) return g_cb[i].mem.map; return NULL; }
static void dt_vk(int fight, int idx, int ok, const Cmd *m, int indexed, const BufRef *ib) {
    const uint64_t *a = m->a;
    unsigned t = (unsigned)a[1] < 3 ? (unsigned)a[1] : 1;
    if (indexed) dt_line("vk", fight, idx, ok, (unsigned)a[0], (int)t, (int)a[2], a[3], (long long)(int32_t)a[4], (unsigned)a[5], (unsigned)a[6], R.prog, R.nattr, R.vattr, R.vbuf, (const uint32_t *)R.vstream, R.ubo, R.ssbo, dt_host);
    else dt_line("vk", fight, idx, ok, (unsigned)a[0], -1, (int)a[2], 0, (long long)a[1], (unsigned)a[3], (unsigned)a[4], R.prog, R.nattr, R.vattr, R.vbuf, (const uint32_t *)R.vstream, R.ubo, R.ssbo, dt_host);
    printf("DTV %d %d", fight, idx);
    if (indexed && ib) {
        const uint8_t *map = dt_map(ib->buf);
        printf(" ib_bound=%s@%llu:%016llx", ib->buf == R.ring ? "ring" : "cb", (unsigned long long)ib->off, (unsigned long long)(map ? dt_fnv(map + ib->off, (size_t)ib->size) : 0));
    }
    if (ok) for (int i = 0; i < 16; i++) {
        if (g_dt_voff[i] == ~0ull) continue;
        const uint8_t *map = dt_map(g_dt_vb[i]);
        printf(" s%d_bound=%s@%llu:%016llx", i, g_dt_vb[i] == R.ring ? "ring" : "cb", (unsigned long long)g_dt_voff[i], (unsigned long long)(map ? dt_fnv(map + g_dt_voff[i], (size_t)R.vbuf[i].size) : 0));
    }
    printf(" | vkfmt");
    for (int i = 0; i < 16 && i < R.nattr; i++) if (R.vattr[i] & 0xff) {
        VkFormat f = vertex_vkfmt((int)(R.vattr[i] & 0xff));
        VkFormatProperties fp; memset(&fp, 0, sizeof fp);
        if (f) vkGetPhysicalDeviceFormatProperties(V.gpu, f, &fp);
        printf(" %d:%d%s", i, (int)f, (fp.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) ? "" : "(NOT a vertex format on this GPU)");
    }
    printf(" | ds=%llx poly=%u,%u,%u,%u polyoff=%g,%g,%g viewport=%g,%g,%g,%g(%d) scissor=%d,%d,%d,%d(%d) drange=%g,%g dclamp=%d restart=%d discard=%d pass=%dx%d ncol=%d depth=%d chanmask=%x blend_on=%x ring_gen=%u\n",
           (unsigned long long)R.ds, R.poly[0], R.poly[1], R.poly[2], R.poly[3], R.polyoff[0], R.polyoff[1], R.polyoff[2], R.viewport[0], R.viewport[1], R.viewport[2], R.viewport[3], R.have_viewport,
           R.scissor[0], R.scissor[1], R.scissor[2], R.scissor[3], R.have_scissor, R.drange[0], R.drange[1], R.depth_clamp, R.restart, R.rast_discard, R.pass_w, R.pass_h, R.ncol, R.depth.tex != NULL, R.chanmask, R.blend_on, R.gen);
}
static void replay(uint64_t handle, int depth);
static void exec(const Cmd *m, int depth) {
    const uint8_t *blob = BLOB(m);
    const uint64_t *a = m->a;
    switch (m->op) {
    case OP_NOP: case OP_DEBUG: case OP_DISCARD: case OP_CONSDILATE: case OP_SUBPIXEL: break;
    case OP_TEXPOOL: R.tpool = P(a[0]); break;
    case OP_SMPPOOL: R.spool = P(a[0]); break;
    case OP_PROGRAM:
        for (int s = 0; s < 6; s++) if (a[1] & (1u << s)) { Prog *p = P(a[0]); R.prog[s] = p && !p->dead && p->st[s].state ? p : NULL; }
        break;
    case OP_UBO: case OP_SSBO: {
        int stage = (int)a[0] % 6, first = (int)a[1], count = (int)a[2], max = m->op == OP_UBO ? 16 : 32;
        Range *dst = m->op == OP_UBO ? R.ubo[stage] : R.ssbo[stage];
        for (int i = 0; i < count && first + i < max; i++) memcpy(&dst[first + i], blob + i * 16, 16);
        break;
    }
    case OP_TEXTURES: {
        int stage = (int)a[0] % 6, first = (int)a[1], count = (int)a[2];
        for (int i = 0; i < count && first + i < 32; i++) {
            uint64_t h;
            unsigned u = (unsigned)(first + i);
            uint32_t dims[4] = {0, 0, 0, 0};
            int isint = 0;
            Tex *t;
            View v;
            SamplerParams sp;
            memcpy(&h, blob + i * 8, 8);
            R.nvn_tex[stage][u] = h;
            if (nvn_front_handle(R.tpool, R.spool, h, &t, &v, &sp) & 1) {      /* what TXQ reports, and whether the shader must use an integer sampler (resolve_handle's rules) */
                int glevels = nvn_front_tex_levels(t), l0 = (v.set & 0x81) == 0x81 ? v.lvl0 : 0, nl = (v.set & 0x81) == 0x81 && v.nlvl > 0 ? v.nlvl : glevels - l0, is3d = t->b.target == 2;
                int layers = (v.set & 0x82) == 0x82 && v.nlay > 0 ? v.nlay : nvn_front_tex_layers(t), nf = (v.set & 0x84) == 0x84 && v.format ? v.format : t->b.format, k = nf >= 0x6D ? nf - 0x6D : (nf - 1) % 12;
                dims[0] = (uint32_t)lvl_(t->b.width, l0); dims[1] = (uint32_t)lvl_(t->b.height, l0);
                dims[2] = is3d ? (uint32_t)lvl_(t->b.depth, l0) : (uint32_t)(t->b.target == 9 ? layers / 6 : layers);
                dims[3] = (uint32_t)(nl > 0 ? nl : 1) | ((uint32_t)is3d << 16);
                if (((nf >= 1 && nf <= 0x30) || (nf >= 0x6D && nf <= 0x78)) && (k == 2 || k == 3 || k == 7 || k == 8 || k == 10 || k == 11)) isint = k == 3 || k == 8 || k == 11 ? 2 : 1;
                if (nf == 0x3E) isint = 1;
            }
            { uint64_t *cd = &R.c2[stage][48 + 2 * u]; if (memcmp(cd, dims, 16)) { memcpy(cd, dims, 16); g_c2_ver[stage]++; } }
            R.tex_int[stage] = (R.tex_int[stage] & ~(1u << u)) | ((uint32_t)(isint != 0) << u);
            R.tex_sint[stage] = (R.tex_sint[stage] & ~(1u << u)) | ((uint32_t)(isint == 2) << u);
        }
        break;
    }
    case OP_VBUF: for (int i = 0; i < (int)a[1] && (int)a[0] + i < 32; i++) memcpy(&R.vbuf[a[0] + i], blob + i * 16, 16); break;
    case OP_VATTR: R.nattr = (int)a[0] < 32 ? (int)a[0] : 32; memcpy(R.vattr, blob, (size_t)R.nattr * 4); break;
    case OP_VSTREAM: for (int i = 0; i < (int)a[0] && i < 32; i++) memcpy(&R.vstream[i], blob + i * 8, 8); break;
    case OP_BLEND: { const uint8_t *b = (const uint8_t *)&a[0]; if (b[7]) nvn_vk_missing("an advanced blend equation (nvnBlendStateSetAdvancedMode)"); memcpy(R.blend[b[0] & 7], b + 1, 6); R.dyn3_dirty = 1; break; }
    case OP_COLOR: { const uint8_t *b = (const uint8_t *)&a[0]; R.blend_on = b[0]; R.logic = b[1]; R.alpha_func = b[2]; R.dyn3_dirty = 1; if (b[1] != 3 && !D.f2.features.logicOp) nvn_vk_missing("a logic op on a GPU without logicOp"); break; }
    case OP_CHANMASK: R.chanmask = (uint32_t)a[0]; R.dyn3_dirty = 1; break;
    case OP_MULTISAMPLE: { const uint8_t *b = (const uint8_t *)&a[0]; memcpy(R.ms, b, 24); R.dyn3_dirty = 1; if (b[3] || b[5]) nvn_vk_missing("a multisample state with coverage-to-colour, coverage modulation, sample locations or raster samples"); break; }
    case OP_POLYGON: memcpy(R.poly, &a[0], 4); R.dyn_dirty = 1; R.dyn3_dirty = 1; break;
    case OP_DEPTHSTENCIL: R.ds = a[0]; R.dyn_dirty = 1; break;
    case OP_VIEWPORTS: if (a[0] == 0 && a[1] > 0) { memcpy(R.viewport, blob, 16); R.have_viewport = 1; R.dyn_dirty = 1; } break;
    case OP_SCISSORS: if (a[0] == 0 && a[1] > 0) { memcpy(R.scissor, blob, 16); if (R.scissor[2] < 0) R.scissor[2] = 0; if (R.scissor[3] < 0) R.scissor[3] = 0; R.have_scissor = 1; R.dyn_dirty = 1; } break;
    case OP_DEPTHRANGES: if (a[0] == 0 && a[1] > 0) { memcpy(R.drange, blob, 8); R.dyn_dirty = 1; } break;
    case OP_TARGETS: {
        const TargetRef *col = (const TargetRef *)blob, *dep = col + 8;
        int n = (int)a[0] < 8 ? (int)a[0] : 8, nn = 0;
        TargetRef nc[8], nd;
        memset(nc, 0, sizeof nc); memset(&nd, 0, sizeof nd);
        for (int i = 0; i < n; i++) if (col[i].tex && !col[i].tex->dead) { nc[i] = col[i]; nn = i + 1; }
        if (dep->tex && !dep->tex->dead) nd = *dep;
        /* the same targets again: the pass goes on. The game sets them before each group of draws: ~100 pass ends a frame on
         * the 70-Mii island, and the 2x2 pass of its 1135 small draws took half of the GPU time in 68 pieces (2026-11-03) */
        if (R.in_pass && nn == R.ncol && !memcmp(nc, R.col, sizeof nc) && !memcmp(&nd, &R.depth, sizeof nd)) {
            if (R.depth.tex && R.depth.tex->vk) ((VTex *)R.depth.tex->vk)->shadow_ok = 0;      /* (as below: a sampled copy is taken again) */
            for (int i = 0; i < R.ncol; i++) if (R.col[i].tex && R.col[i].tex->vk) ((VTex *)R.col[i].tex->vk)->shadow_ok = 0;      /* the colour copies too (issue #41) */
            g_pe_same++;
            break;
        }
        if (g_pe_on > 0 && R.in_pass) {            /* SSBU_VK_PASSWHY: how the targets differ */
            int same_tex = nn == R.ncol && nd.tex == R.depth.tex;
            for (int i = 0; i < 8 && same_tex; i++) same_tex = nc[i].tex == R.col[i].tex;
            g_pe_tgt[same_tex ? 0 : 1]++;
            if (same_tex) { static int said; if (said++ < 6) printf("nvn_vk_passwhy: same textures, other view bytes: depth view %02x %02x %04x %d %d %d %d -> %02x %02x %04x %d %d %d %d; colour 0 %02x %04x %d %d %d %d -> %02x %04x %d %d %d %d\n",
                R.depth.view.set, R.depth.view.target, R.depth.view.format, R.depth.view.lvl0, R.depth.view.nlvl, R.depth.view.lay0, R.depth.view.nlay, nd.view.set, nd.view.target, nd.view.format, nd.view.lvl0, nd.view.nlvl, nd.view.lay0, nd.view.nlay,
                R.col[0].view.set, R.col[0].view.format, R.col[0].view.lvl0, R.col[0].view.nlvl, R.col[0].view.lay0, R.col[0].view.nlay, nc[0].view.set, nc[0].view.format, nc[0].view.lvl0, nc[0].view.nlvl, nc[0].view.lay0, nc[0].view.nlay); }
        }
        pass_end();
        for (int i = 0; i < R.ncol; i++) if (R.col[i].tex && R.col[i].tex->vk) { ((VTex *)R.col[i].tex->vk)->feedback = 0; ((VTex *)R.col[i].tex->vk)->shadow_ok = 0; }
        if (R.depth.tex && R.depth.tex->vk) { ((VTex *)R.depth.tex->vk)->feedback = 0; ((VTex *)R.depth.tex->vk)->shadow_ok = 0; }
        memcpy(R.col, nc, sizeof R.col); R.depth = nd;
        R.ncol = nn; R.have_targets = nn > 0 || nd.tex != NULL;
        R.dyn_dirty = 1;                           /* default viewport / scissor follow the target size */
        break;
    }
    case OP_STENCIL_REF: case OP_STENCIL_VMASK: case OP_STENCIL_MASK: {
        int *dst = m->op == OP_STENCIL_REF ? R.sref : m->op == OP_STENCIL_VMASK ? R.svmask : R.swmask;
        if (a[0] & 1) dst[0] = (int)a[1];
        if (a[0] & 2) dst[1] = (int)a[1];
        R.dyn_dirty = 1;
        break;
    }
    case OP_BLENDCOLOR: memcpy(R.blendc, blob, 16); R.dyn_dirty = 1; break;
    case OP_ALPHAREF: memcpy(&R.alpha_ref, &a[0], 4); break;
    case OP_POINTSIZE: memcpy(&R.point_size, &a[0], 4); break;
    case OP_LINEWIDTH: memcpy(&R.line_width, &a[0], 4); R.dyn_dirty = 1; break;
    case OP_POLYOFFSET: memcpy(R.polyoff, &a[0], 12); R.dyn_dirty = 1; break;
    case OP_SAMPLEMASK: R.sample_mask = (uint32_t)a[0]; R.dyn3_dirty = 1; break;
    case OP_RASTDISCARD: R.rast_discard = a[0] & 1; R.dyn_dirty = 1; break;
    case OP_DEPTHCLAMP: R.depth_clamp = a[0] & 1; R.dyn3_dirty = 1; if ((a[0] & 1) && !D.f2.features.depthClamp) nvn_vk_missing("depth clamp on a GPU without depthClamp"); break;
    case OP_PRIMRESTART: R.restart = a[0] & 1; break;
    case OP_PATCHSIZE: break;                      /* only read by tessellation, which stops at the draw */
    case OP_IMAGES: break;                         /* only read by compute programs: DispatchCompute stops with its name until M3 */
    case OP_FENCE: if (a[0]) { SyncObj *o = P(a[0]); if (!o->dead) o->s = (void *)(uintptr_t)(cmd_submit(NULL, NULL) + 1); } break;
    case OP_WAITSYNC: break;                       /* one queue: what was submitted before has run before */
    case OP_CONSRASTER: if (a[0] & 1) nvn_vk_missing("conservative rasterisation (nvnCommandBufferSetConservativeRasterEnable)"); break;
    case OP_DEPTHBOUNDS: if (a[0] & 1) nvn_vk_missing("the depth bounds test (nvnCommandBufferSetDepthBounds)"); break;
    case OP_RENDER_ENABLE:
        if (a[1] && a[2]) cb_cpu_access(a[2], 32, 1, CBW_READ);     /* OpenGL lands overlapping compute writes before comparing the counters */
        R.render_off = a[1] ? nvn_front_render_off((int)a[1], a[2]) : !(a[0] & 1);
        break;
    case OP_COUNTER_RESET: break;
    case OP_EVENT_SIGNAL:                          /* written when the replay reaches it, as on OpenGL, which lands no compute results there:
                                                    * landing them was a wait for the GPU in every frame of the 70-Mii island (28 ms).
                                                    * SSBU_VK_EVENT_SYNC=1: compute results land first, as before */
        {   static int sync = -1;
            if (sync < 0) sync = getenv("SSBU_VK_EVENT_SYNC") && atoi(getenv("SSBU_VK_EVENT_SYNC"));
            if (sync) { CB_WHY(CBW_GCMD, a[0], 4); cb_sync(); }
        }
        if (a[0]) { if ((int)a[1] == 1) InterlockedExchangeAdd((volatile LONG *)P(a[0]), (LONG)(uint32_t)a[4]); else InterlockedExchange((volatile LONG *)P(a[0]), (LONG)(uint32_t)a[4]); }
        break;
    case OP_EVENT_WAIT: {                          /* the queue stops until the event holds (mode 0) or has reached (mode 1, wrapping) the value */
        uint32_t want = (uint32_t)a[2];
        DWORD t0 = GetTickCount();
        while (a[0]) {
            uint32_t v = *(volatile uint32_t *)P(a[0]);
            if (a[1] == 0 ? v == want : (int32_t)(v - want) >= 0) break;
            if (GetTickCount() - t0 > 5000) { static int nlog; if (nlog++ < 10) printf("nvn_vk: WaitEvent: the event at %llx still holds %u after 5 s (waiting for %s %u); continuing\n", (unsigned long long)a[0], v, a[1] ? ">=" : "==", want); break; }
            Sleep(0);
        }
        break;
    }
    case OP_DEFERRED: {                            /* NVN 55 Bind*Deferred: the array is read now, when the commands run (a[5] = bind op, a[6] = element size) */
        size_t n = (size_t)a[2], es = (size_t)a[6];
        Cmd *t = malloc(sizeof(Cmd) + n * es);
        if (!t) break;
        *t = *m;
        t->op = (uint32_t)a[5];
        if (a[3]) memcpy(BLOB(t), P(a[3]), n * es); else memset(BLOB(t), 0, n * es);
        exec(t, depth);
        free(t);
        break;
    }
    case OP_COUNTER_REPORT:
        if (a[1]) {
            cb_cpu_access(a[1], 16, 3, CBW_GCMD);
            nvn_front_counter_report((int)a[0], a[1]);
            nvn_front_ww_note(a[1], 16); R.gen++;
        }
        break;
    case OP_REPORT_VALUE:
        if (a[1]) {
            cb_cpu_access(a[1], 16, 3, CBW_GCMD);
            nvn_front_report_value((uint32_t)a[0], a[1]);
            nvn_front_ww_note(a[1], 16); R.gen++;
        }
        break;
    case OP_ROWSTRIDE: R.row_stride = (int64_t)a[0]; break;      /* PR #14 (xtlg511): no longer read by the copies (they carry their own strides); kept as state */
    case OP_IMAGESTRIDE: R.image_stride = (int64_t)a[0]; break;
    case OP_BARRIER: if (a[0] & 0x10) nvn_front_barrier_texmem(); break;      /* ordering bits: every draw is recorded in order; feedback is handled at the draw */
    case OP_DISPATCH: { LONG64 t0 = tk(); compute_dispatch((uint32_t)a[0], (uint32_t)a[1], (uint32_t)a[2]); g_tm[2] += tk() - t0; break; }
    case OP_COPY_BUF_BUF: if (cb_touches(a[0], a[2]) || cb_touches(a[1], a[2])) { CB_WHY(CBW_GCMD, a[0], a[2]); cb_sync(); } if (g_cb_nkept) { cb_kept_range(a[0], a[2], 3); cb_kept_range(a[1], a[2], 3); } if (a[0] && a[1]) { memmove(P(a[1]), P(a[0]), (size_t)a[2]); nvn_front_ww_note(a[1], a[2]); } R.gen++; break;      /* guest memory is read / written: what compute wrote must be there (as OpenGL's compute_flush) */
    case OP_UPDATE_UBO: if (cb_touches(a[0] + a[2], a[3])) { CB_WHY(CBW_GCMD, a[0] + a[2], a[3]); cb_sync(); }      /* only over what compute writes (OpenGL lands only overlapping ranges too): 2 waits for the GPU a frame on the island, 5 ms */ if (g_cb_nkept) cb_kept_range(a[0] + a[2], a[3], 3); if (a[0]) { memcpy((uint8_t *)P(a[0]) + a[2], blob, (size_t)a[3]); nvn_front_ww_note(a[0] + a[2], a[3]); } R.gen++; break;
    case OP_CLEAR_BUF: if (cb_touches(a[0], a[1])) { CB_WHY(CBW_GCMD, a[0], a[1]); cb_sync(); } if (g_cb_nkept) cb_kept_range(a[0], a[1], 3); if (a[0]) { uint32_t v = (uint32_t)a[2]; for (uint64_t i = 0; i + 4 <= a[1]; i += 4) memcpy((uint8_t *)P(a[0]) + i, &v, 4); nvn_front_ww_note(a[0], a[1]); } R.gen++; break;
    case OP_CLEARCOLOR: {
        unsigned i = (unsigned)a[0] & 7, mask = (unsigned)a[2] & 15;
        if (!R.have_targets || R.render_off || (int)i >= R.ncol || !R.col[i].tex) break;
        if (R.col[i].tex->vk) ((VTex *)R.col[i].tex->vk)->shadow_ok = 0;
        if (!pass_begin()) break;
        if (mask != 15) {                          /* a partial channel mask only matters for channels the format has */
            Fmt f; int comps = 4, nf = R.col[i].tex->b.format;
            if (nf >= 1 && nf <= 0x30) comps = (nf - 1) / 12 + 1;
            if (!nvn_front_fmt(nf, &f) || (mask & ((1u << comps) - 1)) != (1u << comps) - 1) { if (mask) nvn_vk_missing("ClearColor with a partial channel mask"); break; }
        }
        VkClearAttachment ca;
        VkClearRect cr;
        int sx = R.have_scissor ? R.scissor[0] : 0, sy = R.have_scissor ? R.scissor[1] : 0, sw = R.have_scissor ? R.scissor[2] : R.pass_w, sh = R.have_scissor ? R.scissor[3] : R.pass_h;
        if (R.pass_rs && R.have_scissor) rs_rect(&sx, &sy, &sw, &sh);
        if (sx < 0) { sw += sx; sx = 0; } if (sy < 0) { sh += sy; sy = 0; }
        if (sw > R.pass_w - sx) sw = R.pass_w - sx; if (sh > R.pass_h - sy) sh = R.pass_h - sy;
        if (sw <= 0 || sh <= 0) break;
        memset(&ca, 0, sizeof ca); memset(&cr, 0, sizeof cr);
        ca.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; ca.colorAttachment = i; memcpy(&ca.clearValue.color, blob, 16);
        cr.rect.offset.x = sx; cr.rect.offset.y = sy; cr.rect.extent.width = (uint32_t)sw; cr.rect.extent.height = (uint32_t)sh; cr.layerCount = 1;
        CKPT_OP("clear of an attachment (aspect, w, h, colour attachment)", ca.aspectMask, cr.rect.extent.width, cr.rect.extent.height, ca.colorAttachment);
        vkCmdClearAttachments(R.cmd, 1, &ca, 1, &cr);
        R.frame_clears++; nvn_front_count(2, 1);
        break;
    }
    case OP_CLEARDS: {
        if (!R.have_targets || R.render_off || !R.depth.tex || !((a[0] & 1) || (uint32_t)a[2])) break;
        if (R.depth.tex->vk) ((VTex *)R.depth.tex->vk)->shadow_ok = 0;   /* as OP_CLEARCOLOR above: a sampled copy of the depth must be retaken (issues #29/#34) */
        if (!pass_begin()) break;
        VTex *vt = R.depth.tex->vk;
        VkClearAttachment ca;
        VkClearRect cr;
        int sx = R.have_scissor ? R.scissor[0] : 0, sy = R.have_scissor ? R.scissor[1] : 0, sw = R.have_scissor ? R.scissor[2] : R.pass_w, sh = R.have_scissor ? R.scissor[3] : R.pass_h;
        if (R.pass_rs && R.have_scissor) rs_rect(&sx, &sy, &sw, &sh);
        if (sx < 0) { sw += sx; sx = 0; } if (sy < 0) { sh += sy; sy = 0; }
        if (sw > R.pass_w - sx) sw = R.pass_w - sx; if (sh > R.pass_h - sy) sh = R.pass_h - sy;
        if (sw <= 0 || sh <= 0 || !vt) break;
        memset(&ca, 0, sizeof ca); memset(&cr, 0, sizeof cr);
        ca.aspectMask = ((a[0] & 1) ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) | ((uint32_t)a[2] ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
        if ((ca.aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT) && (vt->aspect & VK_IMAGE_ASPECT_STENCIL_BIT) && ((uint32_t)a[2] & 0xff) != 0xff) {
            stencil_clear_masked((uint32_t)a[2] & 0xff, (uint32_t)a[1], sx, sy, sw, sh);
            ca.aspectMask &= ~(VkFlags)VK_IMAGE_ASPECT_STENCIL_BIT;
        }
        ca.aspectMask &= vt->aspect;
        if (!ca.aspectMask) break;
        memcpy(&ca.clearValue.depthStencil.depth, &a[3], 4); ca.clearValue.depthStencil.stencil = (uint32_t)a[1];
        cr.rect.offset.x = sx; cr.rect.offset.y = sy; cr.rect.extent.width = (uint32_t)sw; cr.rect.extent.height = (uint32_t)sh; cr.layerCount = 1;
        CKPT_OP("clear of an attachment (aspect, w, h, colour attachment)", ca.aspectMask, cr.rect.extent.width, cr.rect.extent.height, ca.colorAttachment);
        vkCmdClearAttachments(R.cmd, 1, &ca, 1, &cr);
        R.frame_clears++; nvn_front_count(2, 1);
        break;
    }
    case OP_DRAW_ARRAYS:
        { LONG64 t0 = tk(); int ok = draw_prepare((unsigned)a[0]); g_tm[8] += tk() - t0; { int dtag = nvn_front_draw_tag(); if (dtag) dt_vk(dtag, nvn_front_draw_tag_next(), ok, m, 0, NULL); } if (!ok) { R.frame_skipped++; nvn_front_count(1, 1); break; } }
        if (D.has_ckpt) ckpt_mark(0, (unsigned)a[0], (uint32_t)a[2], (uint32_t)a[4], (uint32_t)a[1], 0, 0);
        if (a[0] == 2 && a[2] > 2) {             /* line loop (issue #55): Vulkan has no loop topology; the strip is drawn from a staged index buffer (0..count-1, 0) so the closing segment exists */
            uint32_t cnt = (uint32_t)a[2];
            uint64_t bytes = ((uint64_t)cnt + 1) * 4, pos = (R.ring_pos + RING_ALIGN - 1) & ~(uint64_t)(RING_ALIGN - 1);
            if (cnt <= 262144 && pos + bytes <= R.ring_size) {
                uint64_t off = ring_raw(NULL, bytes);
                uint32_t *dst = (uint32_t *)((uint8_t *)R.ring_mem.map + off);
                for (uint32_t i = 0; i < cnt; i++) dst[i] = i;
                dst[cnt] = 0;
                bind_index_buffer(R.ring, off, VK_INDEX_TYPE_UINT32);
                vkCmdDrawIndexed(R.cmd, cnt + 1, (uint32_t)a[4], 0, (int32_t)a[1], (uint32_t)a[3]);
                { static int ll; if (ll++ < 5) printf("nvn_vk: line-loop draw of %u vertices closed with a staged index buffer\n", cnt); }
            } else {
                vkCmdDraw(R.cmd, cnt, (uint32_t)a[4], (uint32_t)a[1], (uint32_t)a[3]);      /* too large to stage: a strip, closing segment skipped */
                { static int ll; if (ll++ < 5) printf("nvn_vk: line-loop draw of %u vertices drawn as a strip (closing segment skipped)\n", cnt); }
            }
        } else vkCmdDraw(R.cmd, (uint32_t)a[2], (uint32_t)a[4], (uint32_t)a[1], (uint32_t)a[3]);
        R.frame_draws++; g_cmd_draws++; nvn_front_count(0, 1);
        break;
    case OP_DRAW_ELEMENTS: {
        unsigned t = (unsigned)a[1] < 3 ? (unsigned)a[1] : 1;
        int count = (int)a[2];
        if (count <= 0 || !a[3]) { int dtag = nvn_front_draw_tag(); if (dtag) dt_vk(dtag, nvn_front_draw_tag_next(), 0, m, 0, NULL); R.frame_skipped++; nvn_front_count(1, 1); break; }
        if (t == 0 && !D.has_iu8) { nvn_vk_missing("8-bit indices on a GPU without VK_EXT_index_type_uint8"); break; }
        BufRef ib = {0};
        g_draw_ib.addr = a[3]; g_draw_ib.size = (uint64_t)count << t; g_draw_ib.align = (uint64_t)1 << t; g_draw_ib.out = &ib;      /* collected with the draw's other ranges (draw_prepare) */
        { LONG64 t0 = tk(); int ok = draw_prepare((unsigned)a[0]); g_draw_ib.out = NULL; g_tm[8] += tk() - t0; { int dtag = nvn_front_draw_tag(); if (dtag) dt_vk(dtag, nvn_front_draw_tag_next(), ok, m, 1, &ib); } if (!ok) { R.frame_skipped++; nvn_front_count(1, 1); break; } }
        bind_index_buffer(ib.buf, ib.off, t == 0 ? VK_INDEX_TYPE_UINT8_EXT : t == 1 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
        if (D.has_ckpt) ckpt_mark(1, (unsigned)a[0], (uint32_t)count, (uint32_t)a[6], 0, (int32_t)a[4], t);
        vkCmdDrawIndexed(R.cmd, (uint32_t)count, (uint32_t)a[6], 0, (int32_t)a[4], (uint32_t)a[5]);
        if (a[0] == 2 && count > 2) {            /* line loop (issue #55): the strip above lacks the closing segment; draw it (last index, first index) from a staged pair */
            unsigned sz = 1u << t;
            uint64_t pos = (R.ring_pos + RING_ALIGN - 1) & ~(uint64_t)(RING_ALIGN - 1);
            if (pos + 2ull * sz <= R.ring_size) {
                uint64_t off = ring_raw(NULL, 2ull * sz);
                uint8_t *dst = (uint8_t *)R.ring_mem.map + off;
                memcpy(dst, (const uint8_t *)P(a[3]) + (uint64_t)(count - 1) * sz, sz);
                memcpy(dst + sz, (const uint8_t *)P(a[3]), sz);
                vkCmdSetPrimitiveTopology(R.cmd, VK_PRIMITIVE_TOPOLOGY_LINE_LIST); g_topo_last = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
                bind_index_buffer(R.ring, off, t == 0 ? VK_INDEX_TYPE_UINT8_EXT : t == 1 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
                vkCmdDrawIndexed(R.cmd, 2, (uint32_t)a[6], 0, (int32_t)a[4], (uint32_t)a[5]);
                { static int ll; if (ll++ < 5) printf("nvn_vk: line-loop draw of %d indices closed with a staged segment\n", count); }
            } else { static int ll; if (ll++ < 5) printf("nvn_vk: line-loop draw of %d indices: closing segment skipped (stream ring full)\n", count); }
        }
        R.frame_draws++; g_cmd_draws++; nvn_front_count(0, 1);
        break;
    }
    case OP_COPY_BUF_TEX: CB_WHY(CBW_TEX, 0, 0); cb_sync(); if (g_cb_nkept) cb_kept_all(3); copy_buf_tex(m); break;
    case OP_COPY_TEX_BUF: {                        /* a0 texture, a3 buffer address, a5 / a6 the strides of its command buffer; blob: view, region (as nvn_gl.c) */
        Tex *t = P(a[0]);
        View v;
        int r[6];
        if (!t || t->dead || !a[3]) break;
        memcpy(&v, blob, sizeof v); memcpy(r, blob + 24, 24);
        CB_WHY(CBW_TEX, a[3], 0); cb_sync();
        if (g_cb_nkept) cb_kept_all(3);
        read_region(t, &v, r, P(a[3]), (int64_t)a[5], (int64_t)a[6]);     /* PR #14 (xtlg511): the strides of its own command buffer */
        R.gen++; g_ring_kgen++;                   /* guest memory changed: ranges are streamed again */
        break;
    }
    case OP_COPY_TEX_TEX: {
        Tex *s = P(a[0]), *d = P(a[3]);
        View sv, dv;
        int sr[6], dr[6];
        if (!s || !d || s->dead || d->dead) break;
        memcpy(&sv, blob, sizeof sv); memcpy(sr, blob + 24, 24); memcpy(&dv, blob + 48, sizeof dv); memcpy(dr, blob + 72, 24);
        if (a[6] & 4) { dr[0] += dr[3]; dr[3] = -dr[3]; }
        if (a[6] & 8) { dr[1] += dr[4]; dr[4] = -dr[4]; }
        blit_tex(s, &sv, sr, d, &dv, dr, (int)(a[6] & 1));
        if (d->vk && ((VTex *)d->vk)->decode == 2) bk_copy(s, &sv, sr, d, &dv, dr);      /* no BC textures on the GPU: the blocks follow */
        if (d->cpu_read && !d->game_inval) vk_copy_back(d, (dv.set & 0x81) == 0x81 ? dv.lvl0 : 0);      /* issue #12: the face paint's BC1 copy */
        break;
    }
    case OP_DOWNSAMPLE: {
        Tex *s = P(a[0]), *d = P(a[1]);
        if (!s || !d || s->dead || d->dead) break;
        int sr[6] = {0, 0, 0, s->b.width, s->b.height, 1}, dr[6] = {0, 0, 0, d->b.width, d->b.height, 1};
        blit_tex(s, NULL, sr, d, NULL, dr, 0);
        break;
    }
    case OP_CLEARTEX: {                            /* a0 texture, a4 channel mask, a5 0 float / 1 int / 2 uint, a6 whole level; blob: view, region, colour (as nvn_gl.c) */
        Tex *t = P(a[0]);
        View v;
        int r[6];
        Fmt f;
        if (!t || t->dead) break;
        memcpy(&v, blob, sizeof v); memcpy(r, blob + 24, 24);
        int level = (v.set & 0x81) == 0x81 ? v.lvl0 : 0, layer = (v.set & 0x82) == 0x82 ? v.lay0 : 0;
        int whole = a[6] || (r[0] == 0 && r[1] == 0 && r[2] == 0 && r[3] >= lvl_(t->b.width, level) && r[4] >= lvl_(t->b.height, level));
        pass_end();
        VTex *vt = vt_get(t);
        int comps = t->b.format >= 1 && t->b.format <= 0x30 ? (t->b.format - 1) / 12 + 1 : 4;
        if (vt->aspect != VK_IMAGE_ASPECT_COLOR_BIT || !nvn_front_fmt(t->b.format, &f) || f.kind == 4 || vt->decode || vt->expand) { nvn_vk_missing("nvnCommandBufferClearTexture of a depth, compressed or 3-component texture"); break; }
        if (!whole || ((unsigned)a[4] & ((1u << comps) - 1)) != (1u << comps) - 1) { nvn_vk_missing("nvnCommandBufferClearTexture of a part of a level or with a partial channel mask"); break; }
        cmd_begin();
        vt_layout(vt, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageSubresourceRange sr = {VK_IMAGE_ASPECT_COLOR_BIT, (uint32_t)level, 1, (uint32_t)(vt->is3d ? 0 : layer), 1};
        VkClearColorValue cv;
        memcpy(&cv, blob + 48, 16);
        CKPT_OP("clear of a texture (image, level, layer)", vt->img, sr.baseMipLevel, sr.baseArrayLayer, 0);
        vkCmdClearColorImage(R.cmd, vt->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cv, 1, &sr);
        vt->shadow_ok = 0;               /* the clear changed the texels: a sampled-while-bound copy is stale (issue #41) */
        t->gpu_written = 1; t->uploaded = 1;
        break;
    }
    case OP_CALL: for (int i = 0; i < (int)a[0]; i++) { uint64_t h; memcpy(&h, blob + i * 8, 8); if (depth < 8) replay(h, depth + 1); } break;
    default: { static char msg[OP_COUNT][64]; snprintf(msg[m->op % OP_COUNT], 64, "nvnCommandBuffer%s", nvn_front_op_name(m->op)); nvn_vk_missing(msg[m->op % OP_COUNT]); break; }
    }
}
static void replay(uint64_t handle, int depth) {
    size_t len = 0;
    uint8_t *data = nvn_front_list_rt(handle, &len);
    if (!data) { static int n; n++; if (n <= 10 || !(n & (n - 1))) { int r1_ra_phase(void); printf("nvn_vk: command handle %llx is unknown or expired (%d so far; depth %d, run-ahead phase at the replay %d)\n", (unsigned long long)handle, n, depth, r1_ra_phase()); } return; }
    for (size_t off = 0; off + sizeof(Cmd) <= len;) {
        const Cmd *m = (const Cmd *)(data + off);
        if (m->size < sizeof(Cmd)) break;
        exec(m, depth);
        off += m->size;
    }
}

/* ---------------------------------------------------------------- the RBackend members */
static void prewarm_wait(void);
static void vk_submit(void *arg) {
    SubmitJob *j = arg;
    if (!V.alive) return;                          /* after the shutdown at exit: the device is gone */
    prewarm_wait();
    LONG64 t0 = tk();
    el_land();
    cb_batch_start();                              /* what the last batch's dispatches wrote is kept, or in guest memory, before this batch reads it */
    g_cb_batch++;
    if (g_cb_nkept) cb_kept_age();
    cb_kept_index();
    LONG64 t1 = tk();
    if (g_in_fight) { g_tl_t0 = t0; g_tl_first = g_tl_last = 0; } else g_tl_t0 = 0;
    nvn_front_batch_begin();
    static int blog = -1; if (blog < 0) blog = getenv("TOMO_BATCHLOG") != NULL;      /* TEST: each batch: draws, dispatches, ms */
    LONG64 bl_d = R.frame_draws, bl_c = R.dispatches;
    if (g_scan_on) { LONG64 ts = tk(); Scan s; scan_begin(&s); for (int i = 0; i < j->count; i++) scan_list(j->handles[i], 0, &s); g_tm[9] += tk() - ts; }      /* session 4: what this batch will need goes to the workers before it is replayed. Before the snap wait (2026-12-15): the look-ahead only reads the lists, so it runs while the scan thread and the guest thread's submission copies finish, instead of after standing idle for them (the big batch waited ~3.7 ms here) */
    LONG64 bl_t0 = tk();
    nvn_front_batch_snap(j, 1);                    /* the write-watch scan; the submission copies (ring_put) */
    LONG64 bl_t1 = tk();
    R.gen++;                                       /* guest memory may have changed since the last batch */
    { void nvn_front_racechk(const uint64_t *handles, int count, int phase); nvn_front_racechk(j->handles, j->count, 1);      /* round 18, TEST (SSBU_RACECHK) */
      for (int i = 0; i < j->count; i++) replay(j->handles[i], 0);
      nvn_front_racechk(j->handles, j->count, 2); }
    nvn_front_batch_snap(j, 0);
    if (blog) { LARGE_INTEGER fq; QueryPerformanceFrequency(&fq); if (nvn_front_frame_next() % 300 < 3) printf("batchlog: frame %lld lists %d draws %lld dispatches %lld scan wait %.2f ms replay %.2f ms\n", (long long)nvn_front_frame_next(), j->count, (long long)(R.frame_draws - bl_d), (long long)(R.dispatches - bl_c), (double)(bl_t1 - bl_t0) * 1000.0 / (double)fq.QuadPart, (double)(tk() - bl_t1) * 1000.0 / (double)fq.QuadPart); }
    cb_batch_end();
    if (g_cpurt_n) rt_copy_back_vk();               /* issue #12: CPU-read targets drawn in this batch, back into guest memory */
    g_tm[7] += t1 - t0; g_tm[3] += tk() - t1;
    nvn_front_count(3, 1);
}
static void vk_submit_async(void *arg) { SubmitJob *j = arg; j->handles = (const uint64_t *)(j + 1); vk_submit(j); }
static void vk_idle(void) { if (V.alive) { cb_poll(); nvn_front_take_dead(vk_drop); } }
static void vk_housekeeping(void *arg) { (void)arg; if (V.alive) nvn_front_take_dead(vk_drop); }
static void vk_flush(void *arg) { (void)arg; if (V.alive) cmd_submit(NULL, NULL); }
static void vk_finish(void *arg) { (void)arg; if (V.alive) { cmd_wait_all(); g_fenced = R.serial; cb_poll(); el_land(); } }
static void vk_fence(void *arg) { SyncJob *j = arg; if (j->o->dead || !V.alive) return; j->o->s = (void *)(uintptr_t)(cmd_submit(NULL, NULL) + 1); }
static void vk_sync_wait(void *arg) {
    SyncJob *j = arg;
    uint64_t want = (uint64_t)(uintptr_t)j->o->s;
    if (!want || !V.alive) { j->result = 3; return; }       /* never fenced */
    want--;
    if (want <= R.done) { if (want > g_fenced) g_fenced = want; j->result = 0; el_land(); return; }
    if (j->timeout && ef_wait(want)) { j->result = 1; g_ef_n++; return; }
    g_ef_full++;
    for (int i = 0; i < NSLOT; i++) {
        Slot *s = &R.slot[i];
        if (!s->pending || s->serial != want) continue;
        LONG64 tw0 = tk();
        VkResult r = vkWaitForFences(V.device, 1, &s->fence, VK_TRUE, j->timeout);
        if (g_tl_t0 && j->timeout) { LONG64 now = tk(); g_tl_sum[3]++; g_tl_sum[4] += now - tw0; g_tl_sum[5] += now - g_tl_t0; }
        { static int sl = -1; if (sl < 0) sl = getenv("TOMO_SYNCLOG") != NULL;      /* TEST: the p99 tail correlates with fence waits (r=0.80, 2026-12-16) but no per-wait durations were logged; report the long ones */
          if (sl) { LARGE_INTEGER fq; QueryPerformanceFrequency(&fq); double ms = (double)(tk() - tw0) * 1000.0 / (double)fq.QuadPart; if (ms > 20.0) printf("vk_sync_wait: frame %lld waited %.2f ms on serial %llu result %d\n", (long long)nvn_front_frame_next(), ms, (unsigned long long)want, (int)r); } }
        if (r == VK_SUCCESS) { if (s->serial > R.done) R.done = s->serial; if (want > g_fenced) g_fenced = want; j->result = 1; cb_poll(); el_land(); } else j->result = r == VK_TIMEOUT ? 2 : 3;
        return;
    }
    if (want > g_fenced) g_fenced = want;
    j->result = 0; el_land();                       /* its command buffer was reused: finished long ago */
}
static void vk_server_wait(void *arg) { SyncJob *j = arg; j->timeout = ~0ull; if (j->o->s) vk_sync_wait(j); j->result = j->o->s != NULL; }
static void vk_sync_drop(void *arg) { SyncObj *o = arg; o->s = NULL; }
static void vk_reset_status(void *arg) { *(int *)arg = 0; }       /* NVN_QUEUE_GET_ERROR_RESULT_GPU_NO_ERROR: a lost device ends the process with its own message */
static void vk_no_grid(void *arg) { nvn_vk_missing("nvnMultisampleStateGetSampleLocationsGrid"); ((int *)arg)[0] = ((int *)arg)[1] = 1; }

/* The window texture as a 24-bit BMP, the file save_bmp of the OpenGL path writes (row 0 of the texture is the top row). */
static void save_bmp_vk(const char *path, VTex *vt) {
    VMem mem;
    int w = vt->w, h = vt->h, bgr = vt->fmt == VK_FORMAT_B8G8R8A8_UNORM || vt->fmt == VK_FORMAT_B8G8R8A8_SRGB;
    if (vt->rs && getenv("SSBU_VK_SHOT_NATIVE") && atoi(getenv("SSBU_VK_SHOT_NATIVE"))) {      /* track O: the scaled image itself, texel for texel (the default below is the game's size, filtered up as the window shows it) */
        VMem m2;
        uint64_t size = (uint64_t)w * h * 4;
        VkBuffer buf = vbuf_new(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, &m2);
        VkBufferImageCopy c;
        if (vt->bpb != 4 || vt->aspect != VK_IMAGE_ASPECT_COLOR_BIT) { vkDestroyBuffer(V.device, buf, NULL); vmem_free(m2); return; }
        pass_end(); cmd_begin();
        VkImageLayout was = vt->layout;
        vt_layout(vt, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        memset(&c, 0, sizeof c);
        c.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; c.imageSubresource.layerCount = 1; c.imageExtent.width = (uint32_t)w; c.imageExtent.height = (uint32_t)h; c.imageExtent.depth = 1;
        vkCmdCopyImageToBuffer(R.cmd, vt->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &c);
        if (was != VK_IMAGE_LAYOUT_UNDEFINED) vt_layout(vt, was);
        cmd_wait_all();
        FILE *f = fopen(path, "wb");
        if (f) {
            uint8_t head[54] = {'B', 'M'};
            uint32_t row = ((uint32_t)w * 3 + 3) & ~3u, fsize = 54 + row * (uint32_t)h, v;
            uint8_t *rowb = calloc(1, row);
            memcpy(head + 2, &fsize, 4); v = 54; memcpy(head + 10, &v, 4); v = 40; memcpy(head + 14, &v, 4); memcpy(head + 18, &w, 4); memcpy(head + 22, &h, 4); head[26] = 1; head[28] = 24;
            fwrite(head, 1, 54, f);
            for (int y = h - 1; y >= 0; y--) {
                const uint8_t *s = (const uint8_t *)m2.map + (size_t)y * w * 4;
                for (int x = 0; x < w; x++) { rowb[x * 3] = s[x * 4 + (bgr ? 0 : 2)]; rowb[x * 3 + 1] = s[x * 4 + 1]; rowb[x * 3 + 2] = s[x * 4 + (bgr ? 2 : 0)]; }
                fwrite(rowb, 1, row, f);
            }
            free(rowb); fclose(f);
            printf("nvn_gl: saved %s (%dx%d)\n", path, w, h);
        }
        vkDestroyBuffer(V.device, buf, NULL); vmem_free(m2);
        return;
    }
    if (vt->rs) { w = vt->t->b.width; h = vt->t->b.height; }      /* track O: read_region takes the game's rectangle */
    if (vt->bpb != 4 || vt->aspect != VK_IMAGE_ASPECT_COLOR_BIT) { printf("nvn_vk: screenshot: the window texture's format %d is not an 8-bit RGBA one; not saved\n", (int)vt->fmt); return; }
    /* session 5: through read_region, the path of ReadTexels / CopyTextureToBuffer (so every screenshot exercises it) */
    int rr[6] = {0, 0, 0, w, h, 1};
    uint8_t *px = malloc((size_t)w * h * 4);
    (void)mem;
    if (!px || !read_region(vt->t, NULL, rr, px, 0, 0)) { free(px); return; }
    uint8_t head[54] = {'B', 'M'}, *rowb;
    uint32_t row = ((uint32_t)w * 3 + 3) & ~3u, size = 54 + row * (uint32_t)h, v;
    FILE *f = fopen(path, "wb");
    if (f) {
        memcpy(head + 2, &size, 4); v = 54; memcpy(head + 10, &v, 4); v = 40; memcpy(head + 14, &v, 4); memcpy(head + 18, &w, 4); memcpy(head + 22, &h, 4); head[26] = 1; head[28] = 24;
        fwrite(head, 1, 54, f);
        rowb = calloc(1, row);
        for (int y = h - 1; y >= 0; y--) {
            const uint8_t *s = px + (size_t)y * w * 4;
            for (int x = 0; x < w; x++) { rowb[x * 3] = s[x * 4 + (bgr ? 0 : 2)]; rowb[x * 3 + 1] = s[x * 4 + 1]; rowb[x * 3 + 2] = s[x * 4 + (bgr ? 2 : 0)]; }
            fwrite(rowb, 1, row, f);
        }
        free(rowb); fclose(f);
        printf("nvn_gl: saved %s (%dx%d)\n", path, w, h);      /* the front end's line, word for word: tests/ref/port_capture.py and the shot tools look for it */
    }
    free(px);
}
static VkSemaphore g_sem[8][2];
static VkSemaphore g_sem_img[16];                  /* session 11: the "rendering finished" semaphore, one per swapchain image */
static int g_isem;
/* Session 11, the PROGRESS BAR: our own overlay, drawn over the swapchain image after the blit of the game's picture (never
 * into the game's textures, so pictures saved by SSBU_SHOT* do not have it). A bar at the bottom of the window:
 *   - while the loading barrier holds a loading screen: the same picture is presented again about ten times a second with
 *     the bar growing (jobs done of jobs queued when the hold began), so the screen is not a still picture;
 *   - while the container store is read from data.arc (first start) and while the preparation runs: a thinner bar on every
 *     presented frame, NOT near a fight.
 * SSBU_VK_PROGRESS=0 turns it off. The image: 8x8, two layers (bar colour, track colour), cleared once; drawn by two blits. */
static struct { VkImage img; VMem mem; int made, on; float frac; int thick; void *bar_arg; int screen; char text[4][48]; } g_ovl = {.on = -1};
/* Session 14: text of the first-run preparation screen. A built-in 5x7 dot font (digits, capitals, % / : . -), each lit dot
 * one blit of the overlay's light layer; no game asset. */
static void ovl_text(uint32_t index, int x, int y, int dot, const char *s) {
    static const char k_ch[] = "0123456789%/:.-ABCDEFGHIKLMNOPRSTUVWXY";
    static const uint8_t k_gl[][7] = {
        {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02},
        {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
        {0x18,0x19,0x02,0x04,0x08,0x13,0x03}, {0x01,0x01,0x02,0x04,0x08,0x10,0x10}, {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}, {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}, {0x00,0x00,0x00,0x1F,0x00,0x00,0x00},
        {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}, {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F},
        {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, {0x11,0x12,0x14,0x18,0x14,0x12,0x11},
        {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, {0x11,0x19,0x15,0x13,0x11,0x11,0x11}, {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
        {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x11,0x11,0x11,0x11,0x11,0x0A,0x04},
        {0x11,0x11,0x11,0x15,0x15,0x15,0x0A}, {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, {0x11,0x11,0x11,0x0A,0x04,0x04,0x04}};
    int W = (int)V.extent.width, H = (int)V.extent.height;
    for (; *s; s++, x += 6 * dot) {
        const char *q = strchr(k_ch, *s);
        if (!q || *s == ' ') continue;
        const uint8_t *g = k_gl[q - k_ch];
        for (int r = 0; r < 7; r++) for (int c = 0; c < 5; c++) {
            if (!(g[r] >> (4 - c) & 1)) continue;
            int run = 1;
            while (c + run < 5 && (g[r] >> (4 - c - run) & 1)) run++;      /* one blit per run of lit dots */
            VkImageBlit b;
            memset(&b, 0, sizeof b);
            b.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; b.srcSubresource.layerCount = 1; b.dstSubresource = b.srcSubresource;
            b.srcOffsets[1].x = 8; b.srcOffsets[1].y = 8; b.srcOffsets[1].z = 1;
            b.dstOffsets[0].x = x + c * dot; b.dstOffsets[0].y = y + r * dot; b.dstOffsets[1].x = x + (c + run) * dot; b.dstOffsets[1].y = y + (r + 1) * dot; b.dstOffsets[1].z = 1;
            if (b.dstOffsets[0].x >= 0 && b.dstOffsets[0].y >= 0 && b.dstOffsets[1].x <= W && b.dstOffsets[1].y <= H)
                vkCmdBlitImage(R.cmd, g_ovl.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, V.images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_NEAREST);
            c += run - 1;
        }
    }
}
/* The on-screen keyboard (osk.c): its picture, drawn there with GDI, copied over the presented frame (inside the
 * picture's 16:9 rectangle). Three staging buffers in turn, so that a new picture is never written into one a frame
 * still in flight reads. The image takes the swapchain's format (UNORM or SRGB) so the blit keeps the values. */
int osk_active(void); int osk_take(uint32_t *dst, LONG *seen); void osk_size(int *w, int *h);      /* osk.c */
static struct { VkImage img; VMem mem; VkFormat fmt; int made, w, h, cur; LONG seen; VkBuffer buf[3]; VMem bmem[3]; } g_osk;
static PresentJob g_osk_job;                       /* the last real present: shown again under the keyboard */
static int g_osk_job_ok;
long long nvn_vk_presents(void) { return (long long)g_vk_frames; }
static void vk_present2(void *arg, int progress);
void nvn_vk_osk_redraw_job(void *arg) { (void)arg; if (V.alive && g_osk_job_ok) vk_present2(&g_osk_job, 1); }
static void osk_draw(uint32_t index) {
    if (!osk_active()) return;
    VkFormat fmt = V.format.format;
    if (!g_osk.buf[0]) {
        osk_size(&g_osk.w, &g_osk.h);
        for (int i = 0; i < 3; i++) g_osk.buf[i] = vbuf_new((uint64_t)g_osk.w * g_osk.h * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, &g_osk.bmem[i]);
    }
    if (g_osk.made && g_osk.fmt != fmt) { cmd_wait_all(); vkDestroyImage(V.device, g_osk.img, NULL); vmem_free(g_osk.mem); g_osk.made = 0; }
    int fresh = 0;
    if (!g_osk.made) {
        VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        VkMemoryRequirements rq;
        ci.imageType = VK_IMAGE_TYPE_2D; ci.format = fmt; ci.extent.width = (uint32_t)g_osk.w; ci.extent.height = (uint32_t)g_osk.h; ci.extent.depth = 1;
        ci.mipLevels = 1; ci.arrayLayers = 1; ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT; ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VKC(vkCreateImage(V.device, &ci, NULL, &g_osk.img));
        vkGetImageMemoryRequirements(V.device, g_osk.img, &rq);
        g_osk.mem = vmem_alloc(rq, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
        VKC(vkBindImageMemory(V.device, g_osk.img, g_osk.mem.mem, g_osk.mem.off));
        g_osk.made = 1; g_osk.fmt = fmt; g_osk.seen = -1; fresh = 1;
    }
    int next = (g_osk.cur + 1) % 3;
    if (osk_take((uint32_t *)g_osk.bmem[next].map, &g_osk.seen)) {
        g_osk.cur = next;
        image_barrier(g_osk.img, VK_IMAGE_ASPECT_COLOR_BIT, fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy cp;
        memset(&cp, 0, sizeof cp);
        cp.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; cp.imageSubresource.layerCount = 1;
        cp.imageExtent.width = (uint32_t)g_osk.w; cp.imageExtent.height = (uint32_t)g_osk.h; cp.imageExtent.depth = 1;
        vkCmdCopyBufferToImage(R.cmd, g_osk.buf[next], g_osk.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
        image_barrier(g_osk.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    } else if (fresh) return;                      /* nothing to show yet */
    void display_fit(int sw, int sh, int dw, int dh, int out[4]);
    int d4[4];
    display_fit(16, 9, (int)V.extent.width, (int)V.extent.height, d4);
    VkImageBlit b;
    memset(&b, 0, sizeof b);
    b.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; b.srcSubresource.layerCount = 1; b.dstSubresource = b.srcSubresource;
    b.srcOffsets[1].x = g_osk.w; b.srcOffsets[1].y = g_osk.h; b.srcOffsets[1].z = 1;
    b.dstOffsets[0].x = d4[0]; b.dstOffsets[0].y = d4[1]; b.dstOffsets[1].x = d4[0] + d4[2]; b.dstOffsets[1].y = d4[1] + d4[3]; b.dstOffsets[1].z = 1;
    vkCmdBlitImage(R.cmd, g_osk.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, V.images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_LINEAR);
}
static void menu_vk_draw(uint32_t index);          /* U1: the settings menu (nvn_vk_menu.c, included below) */
static void overlay_draw(uint32_t index) {
    osk_draw(index);
    menu_vk_draw(index);                           /* U1: over the keyboard; returns at once unless SSBU_MENU / graphics.ini menu = on */
    if (g_ovl.on < 0) g_ovl.on = !(getenv("SSBU_VK_PROGRESS") && !atoi(getenv("SSBU_VK_PROGRESS")));
    if ((!g_ovl.on && !g_ovl.screen) || g_ovl.thick <= 0) return;
    if (g_ovl.thick < 8) g_ovl_frames++;
    VkImageSubresourceRange sr2 = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (!g_ovl.made) {
        VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        VkMemoryRequirements rq;
        VkClearColorValue c0 = {{0.92f, 0.92f, 0.92f, 1.0f}}, c1 = {{0.06f, 0.06f, 0.06f, 1.0f}};
        ci.imageType = VK_IMAGE_TYPE_2D; ci.format = VK_FORMAT_B8G8R8A8_UNORM; ci.extent.width = 8; ci.extent.height = 8; ci.extent.depth = 1; ci.mipLevels = 1; ci.arrayLayers = 2;
        ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL; ci.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE; ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VKC(vkCreateImage(V.device, &ci, NULL, &g_ovl.img));
        vkGetImageMemoryRequirements(V.device, g_ovl.img, &rq);
        g_ovl.mem = vmem_alloc(rq, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
        VKC(vkBindImageMemory(V.device, g_ovl.img, g_ovl.mem.mem, g_ovl.mem.off));
        image_barrier(g_ovl.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdClearColorImage(R.cmd, g_ovl.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c0, 1, &sr2);
        sr2.baseArrayLayer = 1;
        vkCmdClearColorImage(R.cmd, g_ovl.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c1, 1, &sr2);
        image_barrier(g_ovl.img, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        g_ovl.made = 1;
    }
    int W = (int)V.extent.width, H = (int)V.extent.height, th = g_ovl.thick * H / 720, x0 = W / 10, x1 = W - W / 10, y1 = H - H / 40, y0;
    float f = g_ovl.frac < 0 ? 0 : g_ovl.frac > 1 ? 1 : g_ovl.frac;
    if (th < 2) th = 2;
    y0 = y1 - th;
    if (x1 - x0 < 8 || y0 < 0) return;
    for (int pass = 0; pass < 2; pass++) {          /* the track, then the bar over it */
        VkImageBlit b;
        int xe = pass ? x0 + (int)((float)(x1 - x0) * f) : x1;
        if (xe <= x0) continue;
        memset(&b, 0, sizeof b);
        b.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; b.srcSubresource.layerCount = 1; b.srcSubresource.baseArrayLayer = pass ? 0 : 1;
        b.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; b.dstSubresource.layerCount = 1;
        b.srcOffsets[1].x = 8; b.srcOffsets[1].y = 8; b.srcOffsets[1].z = 1;
        b.dstOffsets[0].x = pass ? x0 : x0 - 2; b.dstOffsets[0].y = pass ? y0 : y0 - 2; b.dstOffsets[1].x = pass ? xe : x1 + 2; b.dstOffsets[1].y = pass ? y1 : y1 + 2; b.dstOffsets[1].z = 1;
        CKPT_OP("progress bar blit (swapchain image, index)", V.images[index], index, 0, 0);
        vkCmdBlitImage(R.cmd, g_ovl.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, V.images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_NEAREST);
    }
    if (g_ovl.screen) {                             /* session 14: the first-run preparation screen: four lines of text over the bar */
        int dot = H / 180 > 1 ? H / 180 : 2;
        for (int i = 0; i < 4; i++) if (g_ovl.text[i][0]) { int d = i ? dot : dot * 2; ovl_text(index, (W - (int)strlen(g_ovl.text[i]) * 6 * d) / 2, H / 4 + i * dot * 22, d, g_ovl.text[i]); }
    }
}
static void vk_present2(void *arg, int progress);
/* Session 14: THE KEPT PRESENT. vk_present2 has blitted and submitted the frame; when display.c says the frame is to be shown
 * at the next tick, vkQueuePresentKHR is not called there: what it needs is kept here and the vsync thread posts
 * nvn_vk_present_flush_job at the tick (render thread, between two other jobs). An out-of-date swapchain found here is
 * made again at the next present (not in the middle of a frame's commands). */
int display_present_defer(void); int display_present_due(void); void display_present_flushed(void); void display_present_done(int fight);      /* display.c */
int display_window_hidden(void);                          /* display.c: minimised or hidden window */
static struct { int on, suboptimal, fight, recreate; VkSwapchainKHR sc; uint32_t index; VkSemaphore rend; } g_pend;
static volatile LONG64 g_gap_prev, g_gap_max, g_wd_beat;
/* Consume a signalled binary semaphore whose present operation was abandoned (swapchain recreated/destroyed while the
 * frame was kept). The command buffer already signalled it; submitting a wait with no commands clears the signal so
 * the per-image semaphore can be used again without an invalid double-signal. */
static void queue_consume_semaphore(VkSemaphore sem) {
    if (!sem) return;
    VkFence f = VK_NULL_HANDLE;
    VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateFence(V.device, &fi, NULL, &f) != VK_SUCCESS) return;
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkSubmitInfo sb = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    sb.waitSemaphoreCount = 1; sb.pWaitSemaphores = &sem; sb.pWaitDstStageMask = &stage;
    VkResult sr = vkQueueSubmit(V.queue, 1, &sb, f);
    if (sr == VK_SUCCESS) (void)vkWaitForFences(V.device, 1, &f, VK_TRUE, 5000000000ull);
    else vk_ok("vkQueueSubmit (drain present semaphore)", sr);
    vkDestroyFence(V.device, f, NULL);
}
static void present_flush(void) {
    if (!g_pend.on) return;
    g_pend.on = 0;
    display_present_flushed();
    if (g_pend.sc != V.swapchain || !V.swapchain) {            /* the swapchain was made again meanwhile: the image went with it */
        queue_consume_semaphore(g_pend.rend);                  /* clear the frame's signal before this semaphore is reused */
        display_present_done(g_pend.fight);                    /* keep the display pacing timeline continuous */
        return;
    }
    VkPresentInfoKHR pr = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pr.waitSemaphoreCount = 1; pr.pWaitSemaphores = &g_pend.rend; pr.swapchainCount = 1; pr.pSwapchains = &g_pend.sc; pr.pImageIndices = &g_pend.index;
    VkResult r = vkQueuePresentKHR(V.queue, &pr);
    display_present_done(g_pend.fight);
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR || g_pend.suboptimal) g_pend.recreate = 1;
    else vk_ok("vkQueuePresentKHR", r);
    if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) { LONG64 nowt = tk(); if (g_gap_prev && nowt - g_gap_prev > g_gap_max) g_gap_max = nowt - g_gap_prev; g_gap_prev = nowt; g_wd_beat = nowt; }
}
void nvn_vk_present_flush_job(void *arg) { (void)arg; if (V.alive) present_flush(); }
#include "nvn_vk_menu.c"                          /* U1: the settings menu over the picture (menu.cpp builds it) */
#include "nvn_vk_flash.c"                         /* session 13: the white-flash detector (fl_pass, fl_capture, fl_shutdown) */
/* nvn_vk_m4.c m4_barrier, render thread, g_sh_lock NOT held: the held loading screen once more, with the bar at `frac` */
static void present_progress(float frac) { if (!g_ovl.bar_arg) return; g_ovl.frac = frac; g_ovl.thick = 8; vk_present2(g_ovl.bar_arg, 1); g_ovl.thick = 0; }
/* Session 14, THE FIRST-RUN PREPARATION (the owner's order: "all at the first launch, then never again, with a percentage").
 * graphics.ini shader_prepare = first_run (default) | background | off; SSBU_VK_PREPARE=<the same words> wins.
 * At the game's FIRST present of a start without the preparation's marker (first start on this GPU + driver + version of
 * ours, or new game data: prep_main removed the marker), the render thread keeps that present and shows a screen of its
 * own ten times a second (dark picture, "PREPARING SHADERS NN %", stages done / known so far, time left, the bar) while
 * the preparation runs with EVERY worker at normal priority (g_prep_urgent): the container store, every stage of every
 * container, every stage library into the driver's pipeline cache. The game's main thread stands in its present. At the
 * end the pipeline cache and the marker are written here (a thread of its own writes the file), then the game goes on.
 * The window closed meanwhile: the hold ends at once, the exit path saves the pipeline cache (what was added), no marker:
 * the next start shows the screen again and finds the stage records and the cache of the part already done.
 * NOT covered (said in the log line at the end): pipelines of pairs never drawn on this PC are still linked at their first
 * loading screen or draw (a link is 0.011 ms on NVIDIA, up to 3.9 ms on Intel). */
extern volatile LONG g_display_close;              /* display.c */
static void prep_first_hold(LONG64 frame) {
    static int done, mode = -1;
    if (done) return;
    if (mode < 0) { const char *e = getenv("SSBU_VK_PREPARE"); mode = e ? (!_stricmp(e, "background") ? 1 : !_stricmp(e, "off") ? 2 : 0) : gfx_options()->shader_prepare; }
    /* 2026-10-16: on a PREPARED start with shader_load = start (g_prep_loadall, nvn_vk_m4.c prep_start) the same screen
     * says "LOADING SHADERS": the game's first present waits until every container is in memory (the work began at the
     * device's creation, during the white screen of the game's own boot; this shows what is left) */
    int loadall = g_prep_marked && g_prep_loadall;
    if ((mode && !loadall) || !g_prep_thread || (g_prep_marked && !loadall) || g_prep_limited || !g_ovl.bar_arg) { done = 1; if (frame < 3) printf("nvn_vk_prep: first-run screen not shown: %s\n", mode == 1 ? "shader_prepare = background" : mode == 2 ? "shader_prepare = off" : !g_prep_thread ? "no preparation on this device (no stage libraries)" : g_prep_marked ? "the marker of an earlier run is there: everything was prepared for this GPU, driver and version; straight to the game (shader_load = loading)" : "test limit"); return; }
    if (g_prep_state == 2 || g_prep_state == 3) { done = 1; if (loadall) printf("nvn_vk_prep: SHADERS LOADED AT START: everything was in memory before the game's first frame (%lld): no wait\n", (long long)frame); return; }
    LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
    LONG64 t0 = tk(), tlog = t0, tprog = t0, dn_last = -1;
    int stopped = 0, stuck = 0;
    done = 1;
    if (loadall) printf("nvn_vk_prep: LOADING SHADERS: the game is held at its first frame (%lld) until every container of the game's data is in memory (%lld of %lld stage jobs done, %d of %d files read so far); %d workers at normal priority\n", (long long)frame, (long long)g_pq_done, (long long)g_pq_queued, g_prep_read, g_prep_nfiles, g_pw_nthread);
    else printf("nvn_vk_prep: FIRST-RUN PREPARATION: no marker %s for this GPU, driver and version (first start here, a new driver, or new game data): the game is held at its first frame (%lld) until every shader is prepared; %d workers at normal priority\n", g_prep_marker, (long long)frame, g_pw_nthread);
    fflush(stdout);
    g_ovl.screen = 1;
    for (;;) {
        int st = g_prep_state;
        if (st == 2 || st == 3) break;
        if (g_display_close || g_m4_quit) { stopped = 1; break; }
        g_prep_urgent = 1;
        WakeAllConditionVariable(&g_jq_cv);
        LONG64 dn = g_pq_done, qd = g_pq_queued, left_files = g_prep_nfiles - g_prep_read;
        double el = (double)(tk() - t0) / (double)fq.QuadPart, f;
        if (loadall) {   /* a safety net, never seen: no job done and no file read for 30 s = let the game go on (the loading screens make the rest) */
            if (dn + g_prep_read != dn_last) { dn_last = dn + g_prep_read; tprog = tk(); }
            else if (tk() - tprog > 30 * fq.QuadPart) { stuck = 1; break; }
        }
        /* the store (reading data.arc) is the first tenth; then jobs done of jobs known + about 90 a file not read yet */
        if (st == 5 || !g_prep_nfiles) f = 0.10 * (double)g_store_pct / 100.0;
        else f = 0.10 + 0.90 * (qd > 0 ? (double)dn / (double)(qd + left_files * 90) : 0.0);
        if (f > 0.999) f = 0.999;
        int pct = (int)(f * 100.0), eta = f > 0.03 && el > 3 ? (int)(el * (1.0 - f) / f) : -1;
        if (loadall) f = qd > 0 ? (double)dn / (double)(qd + left_files * 90) : 0.0;
        if (f > 0.999) f = 0.999;
        pct = (int)(f * 100.0); eta = f > 0.03 && el > 3 ? (int)(el * (1.0 - f) / f) : -1;
        snprintf(g_ovl.text[0], sizeof g_ovl.text[0], loadall ? "LOADING SHADERS %d %%" : "PREPARING SHADERS %d %%", pct);
        if (st == 5 || !g_prep_nfiles) snprintf(g_ovl.text[1], sizeof g_ovl.text[1], "READING THE GAME DATA");
        else snprintf(g_ovl.text[1], sizeof g_ovl.text[1], "%lld / %lld", (long long)dn, (long long)(qd + left_files * 90));
        if (eta >= 0) snprintf(g_ovl.text[2], sizeof g_ovl.text[2], "ABOUT %d:%02d LEFT", eta / 60, eta % 60); else snprintf(g_ovl.text[2], sizeof g_ovl.text[2], "TIME LEFT: ...");
        snprintf(g_ovl.text[3], sizeof g_ovl.text[3], loadall ? "NO SHADER LOADING BEFORE A FIGHT" : "FIRST START ONLY");
        present_progress((float)f);
        if (tk() - tlog > 10 * fq.QuadPart) { tlog = tk(); printf("nvn_vk_prep: %s screen: %d %%, %lld of about %lld stages, %.0f s so far, about %d s left\n", loadall ? "loading" : "first-run", pct, (long long)dn, (long long)(qd + left_files * 90), el, eta); fflush(stdout); }
        Sleep(100);
    }
    g_prep_urgent = 0;
    g_ovl.screen = 0;
    double el = (double)(tk() - t0) / (double)fq.QuadPart;
    if (loadall) {
        if (stopped) printf("nvn_vk_prep: LOADING SHADERS stopped after %.1f s (the window was closed)\n", el);
        else if (stuck) printf("nvn_vk_prep: LOADING SHADERS: no progress for 30 s (%lld of %lld jobs, %d of %d files): the game goes on, the rest is made at the loading screens\n", (long long)g_pq_done, (long long)g_pq_queued, g_prep_read, g_prep_nfiles);
        else printf("nvn_vk_prep: SHADERS LOADED AT START: the game's first frame waited %.1f s; %lld stage jobs, every container of the game's data in memory (memory: the FINISHED line above)\n", el, (long long)g_pq_done);
        fflush(stdout);
        return;
    }
    if (stopped) printf("nvn_vk_prep: FIRST-RUN PREPARATION STOPPED after %.1f s (the window was closed): the pipeline cache is saved on the exit path, no marker: the next start goes on from the stage records and the cache\n", el);
    else {
        printf("nvn_vk_prep: FIRST-RUN PREPARATION FINISHED in %.1f s on %d workers (state %d): %lld stage jobs; the pipeline cache and the marker are written now; pipelines of pairs never drawn on this PC are NOT made here (linked at their first loading screen)\n", el, g_pw_nthread, g_prep_state, (long long)g_pq_done);
        if (InterlockedExchange(&g_pcsave_want, 0)) pcache_save_at(1, 1);
    }
    fflush(stdout);
}
static void dq_frame(long long frame);
static void vk_present(void *arg) { vk_present2(arg, 0); ef_frame_end(); dq_frame(nvn_front_frame_next()); }
#ifdef __ANDROID__
/* The app in the background: its surface is dead. The render thread stands here, so the game's threads wait for it as for a long
 * frame; when the app is back it draws to a new surface of the window Android gave it. */
int display_app_background(void);
static void android_background_hold(void) {
    if (!display_app_background()) return;
    printf("nvn_vk: the app is in the background at frame %lld: the game waits\n", (long long)nvn_front_frame_next()); fflush(stdout);
    cmd_wait_all();
    swapchain_destroy();
    vkDestroySurfaceKHR(V.instance, V.surface, NULL);
    V.surface = NULL;
    for (;;) {
        while (display_app_background()) { g_wd_beat = tk(); Sleep(50); }
        if (SDL_Vulkan_CreateSurface((SDL_Window *)V.hwnd, V.instance, NULL, &V.surface)) break;
        g_wd_beat = tk(); Sleep(100);                  /* its new window is not there yet */
    }
    printf("nvn_vk: the app is back\n"); fflush(stdout);
}
#endif
static void vk_present2(void *arg, int progress) {
    PresentJob *j = arg;
    static int shot = -2, every, shot_from, shot_to;
    if (!V.alive) return;
    LONG64 t_present = tk();
    LONG64 tp[8] = {0, 0, 0, 0, 0, 0, 0, 0};      /* round 17: the present job timed in parts ("nvn_vk_presentlong:"): after the barrier, before / after the kept present of the last frame, after the acquire, after the blit's submission, after the present call, after the front end's frame end */
    Tex *t = j->win && j->index >= 0 && j->index < j->win->count ? j->win->tex[j->index] : NULL;
    VTex *vt = t && !t->dead ? t->vk : NULL;
    LONG64 frame = nvn_front_frame_next();
    if (vt && t->alias_from && !progress) { alias_refresh_vk(t, 1); vt = t->vk; }
    if (g_probe_n && !progress) {                  /* TEST (SSBU_VK_UILOG): the centre texels of every colour target of the logged frame, and the window texture */
        if (t && g_probe_n < 64) g_probe_tex[g_probe_n++] = t;
        for (int k = 0; k < g_probe_n; k++) {
            Tex *pt = g_probe_tex[k];
            uint8_t px[256];
            if (!pt || pt->dead || !pt->vk || ((VTex *)pt->vk)->decode || ((VTex *)pt->vk)->expand || ((VTex *)pt->vk)->samples > 1 || ((VTex *)pt->vk)->bpb > 8) continue;
            int bpb = ((VTex *)pt->vk)->bpb, rr[6] = {pt->b.width / 2 - 1, pt->b.height / 2 - 1, 0, 3, 3, 1};
            if (pt->b.width < 3 || pt->b.height < 3) continue;
            memset(px, 0xee, sizeof px);
            size_t got = read_region(pt, NULL, rr, px, 0, 0);
            printf("nvn_vk_probe: %dx%d format 0x%x%s: %zu bytes:", pt->b.width, pt->b.height, pt->b.format, pt == t ? " (window texture shown)" : "", got);
            for (int q = 0; q < 9 * bpb && q < 36; q++) printf("%s%02x", q % bpb ? "" : " ", px[q]);
            printf("\n");
        }
        g_probe_n = 0;
        cmd_begin();
    }
    if (!progress && (frame == 300 || frame == 1200) && t) printf("nvn_vk_alias: frame %lld: window texture %dx%d format 0x%x rt_tick %lld, takes from %p (rt_tick %lld), took %lld; %lld alias copies so far\n",
        (long long)frame, t->b.width, t->b.height, t->b.format, t->rt_tick, (void *)t->alias_from, t->alias_from ? t->alias_from->rt_tick : 0, t->alias_tick, (long long)g_alias_copies);
    {   /* session 12, TEST ONLY: SSBU_VK_WD_TEST=<frame>[,<seconds>] holds the render thread at that frame (default 12 s), to see the watchdog's report */
        static int wt = -2, ws = 12;
        if (wt == -2) { const char *e = getenv("SSBU_VK_WD_TEST"); wt = e ? atoi(e) : -1; if (e && strchr(e, ',')) ws = atoi(strchr(e, ',') + 1); }
        if (wt > 0 && frame == wt && !progress) { printf("nvn_vk_watchdog: TEST: the render thread is held %d s at frame %lld (SSBU_VK_WD_TEST)\n", ws, (long long)frame); fflush(stdout); wt = -1; Sleep((DWORD)ws * 1000); }
    }
    if (progress) goto swap;
    if (j != &g_osk_job) { g_osk_job = *j; g_osk_job_ok = 1; }      /* osk.c: what to show again under the keyboard */
    if (g_tl_t0 && g_tl_first) { LONG64 now = tk(); g_tl_sum[0] += g_tl_first - g_tl_t0; g_tl_sum[1] += g_tl_last - g_tl_t0; g_tl_sum[2] += now - g_tl_t0; g_tl_n++; g_tl_first = 0; }
    if (g_pt_on > 0 && g_in_fight) g_pt_frames++;
    if (j->win) for (int i = 0; i < j->win->count && i < 8; i++) wintex_note(j->win->tex[i]);
    g_ovl.bar_arg = arg;
    g_wd_where = 1;
    m4_barrier(frame, R.frame_draws);
    prep_first_hold(frame);                        /* session 14: the first-run preparation screen (returns at once on every later present) */
    g_wd_where = 0;
    g_ovl.bar_arg = NULL;
    tp[0] = tk();
    /* the thin bar of a normal frame: the store being read, or the preparation running, and no fight near */
    g_ovl.thick = 0;
    if ((g_prep_state == 5 || g_prep_state == 1) && !fight_recent()) {
        g_ovl.thick = 4;
        g_ovl.frac = g_prep_state == 5 ? (float)g_store_pct / 100.0f : g_prep_nfiles ? (float)g_pq_done / (float)(g_pq_queued > 0 ? g_pq_queued + (LONG64)(g_prep_nfiles - g_prep_read) * 90 : 1) : 0;      /* about 90 variations a file */
    }
    g_render_tid = GetCurrentThreadId();
    if (g_skip_fr_n) { g_skip_frames++; printf("nvn_vk_skipf: frame %lld (%s): %lld draws left out (shader_wait = skip)\n", (long long)frame, g_in_fight ? "fight" : "no fight", (long long)g_skip_fr_n); g_skip_fr_n = 0; }
    if (shot == -2) { shot = getenv("SSBU_SHOT") ? atoi(getenv("SSBU_SHOT")) : -1; every = getenv("SSBU_SHOT_EVERY") ? atoi(getenv("SSBU_SHOT_EVERY")) : 0; shot_from = getenv("SSBU_SHOT_FROM") ? atoi(getenv("SSBU_SHOT_FROM")) : 0; shot_to = getenv("SSBU_SHOT_TO") ? atoi(getenv("SSBU_SHOT_TO")) : 0x7fffffff; }
    pass_end();
    { int step = nvn_front_take_step_shot(); if (step && vt) { char path[300]; const char *dir = getenv("SSBU_SHOT_DIR"); snprintf(path, sizeof path, "%s%sstep_%03d.bmp", dir ? dir : "", dir ? "/" : "", step - 1); save_bmp_vk(path, vt); } }
    nvn_front_draw_tag_clear();
    if (j->shot_fight && vt) { char path[300]; const char *dir = getenv("SSBU_SHOT_DIR"); snprintf(path, sizeof path, "%s%sfight_%05d.bmp", dir ? dir : "", dir ? "/" : "", j->shot_fight); save_bmp_vk(path, vt); printf("shot: fight frame %d saved at presented frame %lld (Vulkan)\n", j->shot_fight, (long long)frame); }      /* session 13, SSBU_SHOT_FIGHT */
    if (vt && (frame == shot || (every > 0 && frame >= shot_from && frame <= shot_to && frame % every == 0))) {
        char path[300];
        const char *dir = getenv("SSBU_SHOT_DIR");
        snprintf(path, sizeof path, "%s%sframe_%lld.bmp", dir ? dir : "", dir ? "/" : "", (long long)frame);
        save_bmp_vk(path, vt);
    }
    {   /* round 18, TEST: SSBU_SHOT_BURST=<period>,<length>[,<from>]: of the presented frames with a fight in them (counted
         * here), <length> consecutive ones every <period> are saved as burst_<fight present>_<presented frame>.bmp */
        static int bper = -2, blen, bfrom;
        static LONG64 ffn;
        if (bper == -2) { const char *e = getenv("SSBU_SHOT_BURST"); bper = -1; if (e) sscanf(e, "%d,%d,%d", &bper, &blen, &bfrom); }
        if (bper > 0 && g_in_fight) {
            ffn++;
            if (vt && ffn >= bfrom && ffn % bper < blen) { char path[300]; const char *dir = getenv("SSBU_SHOT_DIR"); snprintf(path, sizeof path, "%s%sburst_%06lld_%lld.bmp", dir ? dir : "", dir ? "/" : "", (long long)ffn, (long long)frame); save_bmp_vk(path, vt); }
        }
    }
    {   /* round 18: SSBU_VK_CAPKEY=1 (F9) or =<virtual key code>: when the key goes down the next 12 presented frames are
         * saved as cap_<press>_<presented frame>.bmp in SSBU_SHOT_DIR, and with SSBU_DRAWTAG=1 the draws of those frames are
         * printed (DT / DTV lines, tag = the presented frame modulo 100000 + 100000). For the player who SEES a picture fault
         * that scripted runs do not show: press while it is on screen. One GetAsyncKeyState per frame, only with the variable. */
        static int ck = -2, left, was_down;
        static LONG64 press;
        if (ck == -2) { const char *e = getenv("SSBU_VK_CAPKEY"); ck = e ? (atoi(e) > 1 ? atoi(e) : 0x78) : 0; if (ck) printf("nvn_vk_capture: key 0x%x saves 12 consecutive frames (SSBU_VK_CAPKEY)\n", ck); }
        if (ck) {
            int down = (GetAsyncKeyState(ck) & 0x8000) != 0;
            if (down && !was_down && !left) { left = 12; press++; printf("nvn_vk_capture: press %lld at presented frame %lld (%s): 12 frames follow\n", (long long)press, (long long)frame, g_in_fight ? "fight" : "no fight"); }
            was_down = down;
            if (left && vt) {
                char path[300]; const char *dir = getenv("SSBU_SHOT_DIR");
                snprintf(path, sizeof path, "%s%scap_%02lld_%lld.bmp", dir ? dir : "", dir ? "/" : "", (long long)press, (long long)frame);
                save_bmp_vk(path, vt);
                if (--left) { extern volatile LONG g_drawtag_next; InterlockedExchange(&g_drawtag_next, (LONG)((frame + 1) % 100000) + 100000); }
            }
        }
    }
    {   /* F12 (display.c), a flicker sample as on OpenGL (job_present): the next 8 presented pictures go to flicker/f<frame>.bmp beside the
         * exe, then the draws of the two frames after them to the session log (flk_log_draw). TOMO_FLICKER_SAMPLE_AT=<frame>: the same in a test. */
        static int left; static long long at = -2;
        int nvn_front_flicker_take(void);
        if (at == -2) at = getenv("TOMO_FLICKER_SAMPLE_AT") ? atoll(getenv("TOMO_FLICKER_SAMPLE_AT")) : -1;
        if (g_flk_log && !--g_flk_log) { printf("flicker sample: draw log done%c", 10); fflush(stdout); setvbuf(stdout, NULL, _IONBF, 0); }
        if ((nvn_front_flicker_take() || frame == at) && !left && !g_flk_log) {
            left = 8;
            CreateDirectoryA("flicker", NULL);
            printf("flicker sample: pictures of frames %lld..%lld in the folder flicker, then the draw log of frames %lld and %lld below%c", (long long)frame, (long long)frame + 7, (long long)frame + 8, (long long)frame + 9, 10);
        }
        if (left > 0 && vt) {
            char path[64]; snprintf(path, sizeof path, "flicker/f%lld.bmp", (long long)frame); save_bmp_vk(path, vt);
            if (!--left) { fflush(stdout); setvbuf(stdout, NULL, _IOFBF, 1 << 20); g_flk_log = 2; }      /* (~1000 writes a draw otherwise: stdout is unbuffered, boot.c) */
        }
        if (g_flk_tex && g_flk_tex->vk && !g_flk_tex->dead) { VTex *bv = g_flk_tex->vk; g_flk_tex = NULL; save_bmp_vk("flicker/backdrop.bmp", bv); printf("flicker sample: backdrop texture dumped at frame %lld%c", (long long)frame, 10); }
        if (g_bd_dump && g_bd_dump->vk && !g_bd_dump->dead) { VTex *bv2 = g_bd_dump->vk; g_bd_dump = NULL; char path[64]; snprintf(path, sizeof path, "flicker/bd_%lld.bmp", (long long)frame); save_bmp_vk(path, bv2); printf("bdlog: fresh texture dumped at frame %lld%c", (long long)frame, 10); }
        for (int s39 = 0; s39 < 4; s39++) if (g_5390_tex[s39] && g_5390_tex[s39]->vk && !g_5390_tex[s39]->dead) { VTex *bv3 = g_5390_tex[s39]->vk; g_5390_tex[s39] = NULL; char path[64]; snprintf(path, sizeof path, "flicker/in5390_%d.bmp", s39); save_bmp_vk(path, bv3); printf("bdlog: #5390 input %d dumped at frame %lld%c", s39, (long long)frame, 10); }
        if (g_thumb_tex && g_thumb_tex->vk && !g_thumb_tex->dead) { VTex *bv4 = g_thumb_tex->vk; g_thumb_tex = NULL; char path[64]; snprintf(path, sizeof path, "flicker/thumbfirst_%lld.bmp", (long long)frame); save_bmp_vk(path, bv4); printf("bdlog: thumbnail dumped at frame %lld%c", (long long)frame, 10); }
    }
    {   /* session 9, SSBU_SHOT_BATTLE=<n>: one picture at the n-th battle frame (dispatches and more than 120 draws), i.e. at the
         * same moment of the fight whatever the loading took: battle_<n>.bmp in SSBU_SHOT_DIR */
        static int bshot = -2;
        if (bshot == -2) bshot = getenv("SSBU_SHOT_BATTLE") ? atoi(getenv("SSBU_SHOT_BATTLE")) : -1;
        if (vt && bshot > 0 && g_battle_frames == bshot) {
            char path[300];
            const char *dir = getenv("SSBU_SHOT_DIR");
            snprintf(path, sizeof path, "%s%sbattle_%d.bmp", dir ? dir : "", dir ? "/" : "", bshot);
            save_bmp_vk(path, vt);
            printf("nvn_vk: picture of battle frame %d saved at frame %lld: %s\n", bshot, (long long)frame, path);
            bshot = -1;
        }
    }
swap: ;
    pass_end();
    tp[1] = tk();
    present_flush();
    tp[2] = tk();                               /* session 14: a present still kept for its tick goes out before the next one is made */
    if (g_pend.recreate) { g_pend.recreate = 0; cmd_wait_all(); swapchain_destroy(); InterlockedIncrement64(&g_vk_recreated); }
#ifdef __ANDROID__
    android_background_hold();
#endif
    /* an extra present of a held loading screen: everything submitted so far is waited for first, so that the semaphore pair
     * taken below has no pending operation (validation run s11v2: VUID-vkAcquireNextImageKHR-semaphore-01779, three times,
     * all at such presents: with one submission a present the pair came round before its command buffer had been waited for) */
    if (progress) cmd_wait_all();
    /* The swapchain has the window texture's colour class: a blit between them then keeps the stored values (the OpenGL
     * path blits with FRAMEBUFFER_SRGB off). */
    int want_srgb = vt && (vt->fmt == VK_FORMAT_R8G8B8A8_SRGB || vt->fmt == VK_FORMAT_B8G8R8A8_SRGB);
    VkFormat want = V.format.format == VK_FORMAT_R8G8B8A8_UNORM || V.format.format == VK_FORMAT_R8G8B8A8_SRGB      /* the order of colours the surface offers: Android has RGBA only (BGRA came out with red and blue swapped) */
                  ? (want_srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM) : (want_srgb ? VK_FORMAT_B8G8R8A8_SRGB : VK_FORMAT_B8G8R8A8_UNORM);
    if (want != V.format.format) { cmd_wait_all(); swapchain_destroy(); V.format.format = want; printf("nvn_vk: swapchain format %d (the window texture's colour class)\n", (int)want); }
    uint32_t index = 0;
    VkResult r = VK_SUCCESS;
    /* one pair of semaphores per present, 8 in turn: a semaphore handed to vkAcquireNextImageKHR must not still be waited
     * for by an earlier submission (validation layer: VUID-vkAcquireNextImageKHR-semaphore-01779) */
    g_isem = (g_isem + 1) % 8;
    if (!g_sem[g_isem][0]) { VkSemaphoreCreateInfo smi = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; VKC(vkCreateSemaphore(V.device, &smi, NULL, &g_sem[g_isem][0])); VKC(vkCreateSemaphore(V.device, &smi, NULL, &g_sem[g_isem][1])); }
    VkSemaphore acq = g_sem[g_isem][0], rend = g_sem[g_isem][1];
    /* While the window is minimised or hidden a zero-area surface makes swapchain creation fail; do not query the
     * surface every frame. The guest and the Vulkan command submissions continue, and the swapchain is made again
     * as soon as the window is visible on restore. */
    int ok = V.swapchain || (!display_window_hidden() && swapchain_create());
    InterlockedIncrement64(&g_wd_try);
    if (ok) {
        g_wd_where = 2;
        r = vkAcquireNextImageKHR(V.device, V.swapchain, 1000000000ull, acq, NULL, &index);
        if (r == VK_ERROR_OUT_OF_DATE_KHR) { cmd_wait_all(); swapchain_destroy(); InterlockedIncrement64(&g_vk_recreated); ok = !display_window_hidden() && swapchain_create(); if (ok) r = vkAcquireNextImageKHR(V.device, V.swapchain, 1000000000ull, acq, NULL, &index); }
        if (ok && r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { vk_ok("vkAcquireNextImageKHR", r); ok = 0; }
    }
    tp[7] = tk();
    if (!ok) { InterlockedIncrement64(&g_vk_skipped); cmd_submit(NULL, NULL); }
    else {
        int suboptimal = r == VK_SUBOPTIMAL_KHR;
        VkImageSubresourceRange sr = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        {   /* session 11: the semaphore a present waits for is one PER SWAPCHAIN IMAGE (validation run s11v3, twice in 9,783
             * frames: VUID-vkQueueSubmit-pSignalSemaphores-00067, "may still be in use by the swapchain", when the driver
             * hands out the same image many times in a row and the ring of 8 comes round); the acquire semaphore stays in the ring */
            if (index < 16) {
                if (!g_sem_img[index]) { VkSemaphoreCreateInfo smi2 = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; VKC(vkCreateSemaphore(V.device, &smi2, NULL, &g_sem_img[index])); }
                rend = g_sem_img[index];
            }
        }
        cmd_begin();
        int fl_layout = vt ? (int)vt->layout : -1, fl_s4[4] = {0, 0, vt ? vt->w : 0, vt ? vt->h : 0};
        if (vt) vt_layout(vt, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        cmd_begin();
        image_barrier(V.images[index], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        if (vt && vt->samples == 1 && !(progress && g_ovl.screen)) {      /* the first-run screen is ours: a dark picture, not the game's frame */
            VkImageBlit b;
            int s4[4] = {0, 0, vt->w, vt->h};
            if (j->win->crop[2] > 0 && j->win->crop[3] > 0) memcpy(s4, j->win->crop, sizeof s4);
            if (vt->rs && j->win->crop[2] > 0 && j->win->crop[3] > 0) {      /* track O: the crop is in the game's pixels */
                int x1 = rs_edge(s4[0] + s4[2], vt->sx, vt->w), y1 = rs_edge(s4[1] + s4[3], vt->sy, vt->h);
                s4[0] = rs_edge(s4[0], vt->sx, vt->w); s4[1] = rs_edge(s4[1], vt->sy, vt->h); s4[2] = x1 - s4[0]; s4[3] = y1 - s4[1];
            }
            memcpy(fl_s4, s4, sizeof fl_s4);           /* PR #8: taken BEFORE rs_reduce: fl_capture reads this rectangle of vt itself, not of a reduction step */
            VTex *src = vt;
            /* PR #24 (v1Ta44): the picture keeps its shape (display.c display_fit): black bars when the window is not the picture's shape (16:9, or wider with widescreen: the crop's own aspect) */
            void display_fit(int sw, int sh, int dw, int dh, int out[4]);
            int d4[4];
            display_fit(s4[2], s4[3], (int)V.extent.width, (int)V.extent.height, d4);
            if (vt->rs && vt->sx > 1.0f) rs_reduce(&src, s4, d4[2], d4[3]);      /* PR #8 (stephenjayakar): track O, supersampling: halved in 2:1 steps to at most twice the picture */
            memset(&b, 0, sizeof b);
            b.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; b.srcSubresource.layerCount = 1; b.dstSubresource = b.srcSubresource;
            b.srcOffsets[0].x = s4[0]; b.srcOffsets[0].y = s4[1]; b.srcOffsets[1].x = s4[0] + s4[2]; b.srcOffsets[1].y = s4[1] + s4[3]; b.srcOffsets[1].z = 1;
            if (d4[2] != (int)V.extent.width || d4[3] != (int)V.extent.height) {
                VkClearColorValue z; memset(&z, 0, sizeof z); z.float32[3] = 1.0f;
                vkCmdClearColorImage(R.cmd, V.images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &z, 1, &sr);
                VkImageMemoryBarrier ib; memset(&ib, 0, sizeof ib);      /* the clear is written before the blit writes over it */
                ib.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER; ib.srcAccessMask = ib.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                ib.oldLayout = ib.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; ib.srcQueueFamilyIndex = ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                ib.image = V.images[index]; ib.subresourceRange = sr;
                vkCmdPipelineBarrier(R.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &ib);
            }
            b.dstOffsets[0].x = d4[0]; b.dstOffsets[0].y = d4[1]; b.dstOffsets[1].x = d4[0] + d4[2]; b.dstOffsets[1].y = d4[1] + d4[3]; b.dstOffsets[1].z = 1;
            if (g_pt_on > 0) pt_mark((int)V.extent.width, (int)V.extent.height, 0, 0, 0, 1, 2);
            CKPT_OP("present blit (swapchain image, index, w)", V.images[index], index, vt->w, 0);
            vkCmdBlitImage(R.cmd, src->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, V.images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_LINEAR);      /* PR #8: src = vt, or the last reduction step */
        } else { VkClearColorValue z; memset(&z, 0, sizeof z); z.float32[3] = 1.0f; vkCmdClearColorImage(R.cmd, V.images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &z, 1, &sr); }
        fl_capture(vt, fl_s4, frame, fl_layout);      /* session 13: 16x9 copy of what is presented, for the flash detector */
        overlay_draw(index);
        menu_vk_swapshot(index, frame);                /* diagnostic: actual swapchain pixels, including overlays, for one requested frame */
        image_barrier(V.images[index], VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        tp[3] = tk();
        cmd_submit(acq, rend);
        tp[4] = tk();
        VkPresentInfoKHR pr = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        pr.waitSemaphoreCount = 1; pr.pWaitSemaphores = &rend; pr.swapchainCount = 1; pr.pSwapchains = &V.swapchain; pr.pImageIndices = &index;
        g_wd_where = 4;
        if (!progress && display_present_defer()) {      /* session 14: the finished frame goes to the window AT THE TICK (display.c): kept here, presented by present_flush */
            g_pend.sc = V.swapchain; g_pend.index = index; g_pend.rend = rend; g_pend.suboptimal = suboptimal; g_pend.fight = g_in_fight; g_pend.on = 1;
            if (display_present_due()) present_flush();
            r = VK_SUCCESS;
        } else {
        r = vkQueuePresentKHR(V.queue, &pr);
        if (!progress) display_present_done(g_in_fight);
        if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR || suboptimal) { cmd_wait_all(); swapchain_destroy(); InterlockedIncrement64(&g_vk_recreated); }
        else vk_ok("vkQueuePresentKHR", r);
        }
        if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) { LONG64 nowt = tk(); if (g_gap_prev && nowt - g_gap_prev > g_gap_max) g_gap_max = nowt - g_gap_prev; g_gap_prev = nowt; g_wd_beat = nowt; }      /* session 12: the watchdog's heartbeat = a frame reached the window */
        if (!progress) InterlockedIncrement64(&g_vk_frames);
    }
    g_wd_where = 0;
    if (progress) { g_ovl_presents++; return; }
    tp[5] = tk();
    g_tm[4] += tp[5] - t_present;
    nvn_front_frame_end(R.frame_draws, R.frame_skipped, R.frame_clears);
    tp[6] = tk();
    { static LONG64 disp_prev; g_in_fight = R.dispatches != disp_prev; disp_prev = R.dispatches; if (g_in_fight) { g_fight_last = frame; if (g_prep_state == 1) g_prep_fight_frames++; } }      /* a frame with compute dispatches (skinning): fighters are on screen */
    {   /* session 9: per-frame record for the "nvn_vk_gpu_fight:" line */
        static LONG64 t_prev;
        LONG64 t_now = tk();
        int battle = g_in_fight && R.frame_draws > 120;      /* the fight draws 126..450 a frame (entrance over 205), loading screens 38..45 */
        if (battle) g_battle_frames++;
        {   /* how long the way to the fight took (menus are scripted by polls, so two runs differ by their loading) */
            static LONG64 t_first, t_load; static int said;
            LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
            if (!t_first) t_first = t_now;
            if (!battle && R.frame_draws <= 60 && frame > 600) { if (!t_load) t_load = t_now; } else if (!battle && R.frame_draws > 60) t_load = 0;      /* t_load: the start of the run of loading-screen frames before the battle */
            if (battle && !said) { said = 1; printf("nvn_vk: first battle frame is frame %lld, %.1f s after the first present; the loading screen before it lasted %.1f s\n", (long long)frame, (double)(t_now - t_first) / (double)fq.QuadPart, t_load ? (double)(t_now - t_load) / (double)fq.QuadPart : 0.0); }
        }
        if (frame >= 0 && frame < FRSTAT_N) {
            LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
            g_fr_fight[frame] = (uint8_t)battle;
            g_fr_wall[frame] = t_prev ? (float)((double)(t_now - t_prev) * 1000.0 / (double)fq.QuadPart) : 0.0f;
            if (battle && g_battle_frames > 30) {  /* round 16: first draws of a pipeline in this frame against the frame's time */
                static int fl = -1;
                double wall = (double)g_fr_wall[frame], k = 1000.0 / (double)fq.QuadPart;
                if (fl < 0) fl = getenv("SSBU_VK_FIRSTLOG") && atoi(getenv("SSBU_VK_FIRSTLOG"));
                g_fu_fight_frames++; if (wall > 20.0) g_fu_fight_slow++;
                if (g_fu_fr_n) {
                    g_fu_frames++; g_fu_total += g_fu_fr_n; g_fu_linked += g_fu_fr_linked; g_fu_made += g_fu_fr_made; g_fu_newsig += g_fu_fr_newsig; g_fu_tk += g_fu_fr_tk;
                    if (wall > 20.0) { g_fu_slow++; if (g_up_fr_n) g_fu_slow_tex++; }
                    if (fl) printf("nvn_vk_first: frame %lld: %lld pipelines drawn for the first time (%lld linked at the draw from ready stage libraries, %lld compiled or waited for, %lld in a pass signature never seen), %.3f ms making them | textures made or read at their use in this frame: %d (%.2f ms, %.0f KB) | %.1f ms since the previous present%s\n",
                                   (long long)frame, (long long)g_fu_fr_n, (long long)g_fu_fr_linked, (long long)g_fu_fr_made, (long long)g_fu_fr_newsig, (double)g_fu_fr_tk * k, g_up_fr_n, (double)g_up_fr_tk * k, (double)g_up_fr_bytes / 1024.0, wall, wall > 20.0 ? "  OVER 20 ms" : "");
                }
            }
            g_fu_fr_n = g_fu_fr_linked = g_fu_fr_made = g_fu_fr_tk = g_fu_fr_newsig = 0;
        }
        t_prev = t_now;
        g_cur_frame = frame + 1;
    }
    {   /* session 8: what this frame paid for textures made or read at their use (hold log), then the textures made ahead */
        LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
        if (holdlog_on() && g_up_fr_tk * 1000 > 3 * fq.QuadPart) { static int nl; if (nl++ < 300) printf("nvn_vk_upl: frame %lld (%s): %d textures made or read at their use, %.1f MB, %.1f ms\n", (long long)frame, g_in_fight ? "fight" : "no fight", g_up_fr_n, (double)g_up_fr_bytes / 1048576.0, (double)g_up_fr_tk * 1000.0 / (double)fq.QuadPart); }
        g_up_fr_tk = g_up_fr_bytes = 0; g_up_fr_n = 0;
        tex_ahead(frame);
        vpool_age();
    }
    if (frame % 300 == 0) {                      /* where the render thread's time went, per frame, in the last 300 frames */
        static LONG64 last[12], last_sets, last_flush, last_reused, last_disp;
        LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
        double k = 1000.0 / (double)fq.QuadPart / 300.0;
        if (g_ts_on > 0) { static double ts_last; static LONG64 n_last; printf("nvn_vk_gpu: frames %lld..%lld: GPU time %.2f ms per frame (first to last command of %lld command buffers finished in the window)\n", (long long)frame - 300, (long long)frame, (g_ts_ns - ts_last) / 1e6 / 300.0, (long long)(g_ts_n - n_last)); ts_last = g_ts_ns; n_last = g_ts_n; }
        texdiag_report("interval totals");
        printf("nvn_vk_perf: frames %lld..%lld ms/frame: batch replay %.2f (of it: dispatch %.2f, draw preparation %.2f, pipelines %.2f, shader modules %.2f), wait for the GPU %.2f, copy-back %.2f (waiting at batch start %.2f), present %.2f | per frame: %.1f dispatches, %.0f descriptor sets allocated, %.0f reused, %.1f submissions | pipelines not made ahead so far: %lld | holds so far: %lld, %.1f ms, longest %.1f ms\n",
               (long long)frame - 300, (long long)frame, (double)(g_tm[3] - last[3]) * k, (double)(g_tm[2] - last[2]) * k, (double)(g_tm[8] - last[8]) * k, (double)(g_tm[5] - last[5]) * k, (double)(g_tm[6] - last[6]) * k,
               (double)(g_tm[0] - last[0]) * k, (double)(g_tm[1] - last[1]) * k, (double)(g_tm[7] - last[7]) * k, (double)(g_tm[4] - last[4]) * k, (double)(R.dispatches - last_disp) / 300.0, (double)(R.sets - last_sets) / 300.0, (double)(R.sets_reused - last_reused) / 300.0, (double)(R.flushes - last_flush) / 300.0, (long long)g_pipe_miss,
               (long long)(g_hold_n[0] + g_hold_n[1] + g_hold_n[2] + g_hold_n[3]), (double)(g_hold_tk[0] + g_hold_tk[1] + g_hold_tk[2] + g_hold_tk[3]) * k * 300.0, (double)g_hold_max * k * 300.0);
        if (g_tl_n) {
            double q = 1000.0 / (double)fq.QuadPart / (double)g_tl_n;
            printf("nvn_vk_timeline: frames %lld..%lld, %lld frames with fighters, ms after the start of the batch replay: first submission to the GPU %.2f, last (the frame is complete on the GPU's queue) %.2f, present job begins %.2f | per frame %.2f submissions between passes (SSBU_VK_SPLIT=%d) | the game's fence waits that had to wait: %.2f per frame, %.2f ms each, ending %.2f ms after the batch start; %lld of %lld fence waits early, %lld reads before their fence; compute buffer table full %lld times so far\n",
                   (long long)frame - 300, (long long)frame, (long long)g_tl_n, (double)g_tl_sum[0] * q, (double)g_tl_sum[1] * q, (double)g_tl_sum[2] * q, (double)g_splits / (double)g_tl_n, g_split,
                   (double)g_tl_sum[3] / (double)g_tl_n, g_tl_sum[3] ? (double)g_tl_sum[4] * 1000.0 / (double)fq.QuadPart / (double)g_tl_sum[3] : 0.0, g_tl_sum[3] ? (double)g_tl_sum[5] * 1000.0 / (double)fq.QuadPart / (double)g_tl_sum[3] : 0.0,
                   (long long)g_ef_n, (long long)(g_ef_n + g_ef_full), (long long)g_ef_reads, (long long)g_cb_rooms);
            g_ef_n = g_ef_full = g_ef_reads = 0;
            memset(g_tl_sum, 0, sizeof g_tl_sum); g_tl_n = 0; g_splits = 0;
        }
        if (g_cb_keep > 0) {
            static LONG64 lh, lf, lfb, ll[5], llb;
            printf("nvn_vk_cbkeep: frames %lld..%lld per frame: %.1f dispatch targets taken from a kept buffer (no copy), %.1f filled from guest memory (%.0f KB), landings: %.2f unused for two batches, %.2f read of an overlapping range, %.2f other extent, %.2f guest-memory command, %.2f the game wrote into the range (%.0f KB copied back; all landings so far %.1f ms of the render thread, the longest %.2f ms; so far %lld through a GPU copy, %lld of them made to finish early, %lld dropped unwritten; %lld ranges read by a draw or dispatch straight from a kept buffer) | kept now %d | write check %s: so far %lld takes of a range that is not write-watched, %lld words the game had changed at a landing (%lld also changed by compute) | SSBU_VK_CBKEEP=%d: trapped accesses so far: %lld reads, %lld writes (%lld of them by the render thread), %lld ranges that could not be protected\n",
                   (long long)frame - 300, (long long)frame, (double)(g_ck_hits - lh) / 300.0, (double)(g_ck_fills - lf) / 300.0, (double)(g_ck_fill_bytes - lfb) / 300.0 / 1024.0, (double)(g_ck_land[0] - ll[0]) / 300.0, (double)(g_ck_land[1] - ll[1]) / 300.0,
                   (double)(g_ck_land[2] - ll[2]) / 300.0, (double)(g_ck_land[3] - ll[3]) / 300.0, (double)(g_ck_land[4] - ll[4]) / 300.0, (double)(g_ck_land_bytes - llb) / 300.0 / 1024.0, (double)g_ck_land_tk * 1000.0 / (double)fq.QuadPart, (double)g_ck_land_max * 1000.0 / (double)fq.QuadPart, (long long)g_ck_async, (long long)g_ck_async_forced, (long long)g_ck_dropped, (long long)g_ck_drawn, g_cb_nkept, g_cb_ww > 0 ? "on" : "off", (long long)g_ck_unwatched, (long long)g_ck_gwords, (long long)g_ck_conflicts,
                   g_cb_keep, (long long)g_cg_reads, (long long)g_cg_writes, (long long)g_cg_render, (long long)g_ck_guard_fail);
            lh = g_ck_hits; lf = g_ck_fills; lfb = g_ck_fill_bytes; memcpy(ll, g_ck_land, sizeof ll); llb = g_ck_land_bytes;
            {   /* V 2026-10-21: landings INSIDE a batch (cb_sync with live buffers) by cause, and ranges put together on the GPU */
                static LONG64 lm[CBW_N], lmb, la, lab;
                LONG64 tot = 0, d[CBW_N];
                for (int w = 0; w < CBW_N; w++) { d[w] = g_ck_mid[w] - lm[w]; tot += d[w]; }
                if (tot || g_ck_asm != la)
                    printf("nvn_vk_cbmid: frames %lld..%lld per frame: %.2f landings of the batch's compute buffers INSIDE the batch (%.0f KB; read of an overlapping range %.2f, offset a descriptor cannot take %.2f, dispatch write over another buffer %.2f, guest-memory command %.2f, texture copy or read-back %.2f, 2048 dispatches %.2f, memory given back %.2f, other %.2f; so far %lld buffers copied by the GPU for them) | %.2f ranges put together on the GPU (%.0f KB) instead (SSBU_VK_CBASM=%d)\n",
                           (long long)frame - 300, (long long)frame, (double)tot / 300.0, (double)(g_ck_mid_bytes - lmb) / 300.0 / 1024.0, (double)d[CBW_READ] / 300.0, (double)d[CBW_ALIGN] / 300.0, (double)d[CBW_WRITE] / 300.0, (double)d[CBW_GCMD] / 300.0,
                           (double)d[CBW_TEX] / 300.0, (double)d[CBW_FULL] / 300.0, (double)d[CBW_RETIRE] / 300.0, (double)d[CBW_OTHER] / 300.0, (long long)g_ck_mid_gpu, (double)(g_ck_asm - la) / 300.0, (double)(g_ck_asm_bytes - lab) / 300.0 / 1024.0, g_cb_asm);
                memcpy(lm, g_ck_mid, sizeof lm); lmb = g_ck_mid_bytes; la = g_ck_asm; lab = g_ck_asm_bytes;
                if (g_mid_reported && g_cur_frame - g_mid_last_frame > 60) {
                    printf("nvn_vk_cbkeep: SLOW PATH ended: the last landing inside a batch was at frame %lld (%lld frames with one since frame %lld)\n", (long long)g_mid_last_frame, (long long)g_mid_run_n, (long long)g_mid_run_start);
                    g_mid_reported = 0;
                }
            }
        }
        {   /* Round 16: the long report every 3000 frames cost the present job 17.5-18.4 ms (runs p16t_bf_g, p16t_zt_g,
             * and the owner's logged sessions: frame 3001 late each time): it now waits for a frame without fighters.
             * SSBU_VK_REPORT_FIGHT=1: at the frame, as before. */
            static int due, infight = -1;
            if (infight < 0) infight = getenv("SSBU_VK_REPORT_FIGHT") && atoi(getenv("SSBU_VK_REPORT_FIGHT"));
            if (frame % 3000 == 0) due = 1;
            if (due && (infight || !g_in_fight)) { m4_report(); due = 0; }
        }
        memcpy(last, g_tm, sizeof last); last_sets = R.sets; last_flush = R.flushes; last_reused = R.sets_reused; last_disp = R.dispatches;
    }
    if (frame % 600 == 0)
        printf("nvn_vk: totals at frame %lld: %lld images made (%lld live, %lld views), %lld uploads (%lld MB), %lld shader modules, %lld pipelines, %lld descriptor sets, %lld command buffers, %lld ring wraps (%lld draws collected again), %lld feedback passes, %lld target syncs, %lld + %lld read-backs landed early, %lld MB device memory\n",
               (long long)frame, (long long)R.images, (long long)R.images_live, (long long)R.views, (long long)R.uploads, (long long)(R.upload_bytes >> 20), (long long)R.modules, (long long)R.pipelines, (long long)R.sets,
               (long long)R.flushes, (long long)R.ring_wraps, (long long)g_ring_redo, (long long)R.feedback, (long long)g_target_syncs, (long long)g_el_tex, (long long)g_el_cb, (long long)(g_mem_total >> 20));
    if (frame % 600 == 0) printf("nvn_vk: image pool at frame %lld: %lld taken over the same memory, %lld from other memory, %d waiting\n", (long long)frame, (long long)g_vpool_same, (long long)g_vpool_other, g_vpool_n);
    if (frame % 600 == 0 && R.dispatches) {
        LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
        printf("nvn_vk: compute at frame %lld: %lld dispatches, %lld KB copied back to guest memory, draws using a vertex buffer written by compute in the same batch: %lld, copy-backs forced inside a batch: %lld, waits for the GPU before a copy-back: %lld (%.1f ms in all), %lld buffers made; words the guest wrote into a range pending copy-back: %lld (also written by compute: %lld)\n",
               (long long)frame, (long long)R.dispatches, (long long)(R.cb_bytes >> 10), (long long)R.cb_draws, (long long)R.cb_syncs, (long long)R.cb_waits, (double)R.cb_wait_ticks * 1000.0 / (double)fq.QuadPart, (long long)R.cb_made,
               (long long)R.cb_guest_words, (long long)R.cb_conflict_words);
    }
    if (frame % 600 == 0) { printf("nvn_vk: images made per NVN texture format (format:count):"); for (int i = 0; i < 256; i++) if (g_fmt_hist[i]) printf(" 0x%x:%u", i, g_fmt_hist[i]); printf("\n"); }
    if (frame % 600 == 0 && g_no_bc) printf("nvn_vk: BC levels decoded on the GPU: %lld in %lld dispatches\n", (long long)g_bcd_levels, (long long)g_bcd_dispatches);
    R.frame_draws = R.frame_skipped = R.frame_clears = 0;
    {   /* Round 17: a present job that took long, in parts (default: 4 ms and more, at most 400 lines a run;
         * SSBU_VK_PRESENTLOG=<ms>, 0 = off). tp[3] is 0 when no swapchain image could be acquired. */
        static int lim = -1, nl;
        LONG64 t_end = tk();
        if (lim < 0) { const char *e = getenv("SSBU_VK_PRESENTLOG"); lim = e ? atoi(e) : 4; }
        if (lim > 0 && tp[3] && nl < 400) {
            LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
            double k = 1000.0 / (double)fq.QuadPart;
            if ((double)(t_end - t_present) * k >= (double)lim) {
                nl++;
                printf("nvn_vk_presentlong: frame %lld (%s): present job %.2f ms = barrier and first-run hold %.2f + pictures %.2f + the kept present of the frame before (queue-present) %.2f + acquire %.2f + blit recorded %.2f + its submission %.2f + defer or queue-present %.2f + front end frame end (frame marks, hitch table, log flush, list collect) %.2f + our reports and look-ahead %.2f\n",
                       (long long)frame, g_in_fight ? "fight" : "no fight", (double)(t_end - t_present) * k, (double)(tp[0] - t_present) * k, (double)(tp[1] - tp[0]) * k, (double)(tp[2] - tp[1]) * k,
                       (double)(tp[7] - tp[2]) * k, (double)(tp[3] - tp[7]) * k, (double)(tp[4] - tp[3]) * k, (double)(tp[5] - tp[4]) * k, (double)(tp[6] - tp[5]) * k, (double)(t_end - tp[6]) * k);
            }
        }
    }
    nvn_wide_poll();                               /* live widescreen: a stretched window re-widens the targets (after this frame's picture is on screen; the progress presents returned above) */
}
/* L1 round 2 (pipe, test): save the picture of a window texture without presenting it (SSBU_SHOT_FIGHT with SSBU_L1_PIPE) */
void nvn_vk_shot_job(void *arg) {
    PresentJob *j = arg;
    Tex *t = j->win && j->index >= 0 && j->index < j->win->count ? j->win->tex[j->index] : NULL;
    VTex *vt = t && !t->dead ? t->vk : NULL;
    if (j->shot_fight && vt) { char path[300]; const char *dir = getenv("SSBU_SHOT_DIR"); snprintf(path, sizeof path, "%s%sfight_%05d.bmp", dir ? dir : "", dir ? "/" : "", j->shot_fight); save_bmp_vk(path, vt); printf("shot: fight frame %d saved from window texture %d (pipe, not presented again)%c", j->shot_fight, j->index, 10); }
}
const RBackend rb_vk = {"vk", vk_submit, vk_submit_async, vk_present, vk_present_movie, vk_fence, vk_sync_wait, vk_server_wait, vk_sync_drop, vk_flush, vk_finish, vk_write_texels, vk_read_texels, vk_housekeeping,
                        vk_reset_status, vk_no_grid, vk_idle};

/* ---------------------------------------------------------------- start and end */
static VTex *dummy_image(VkImageType type, uint32_t layers, VkFlags flags) {
    VTex *vt = calloc(1, sizeof *vt);
    VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    VkMemoryRequirements rq;
    VkClearColorValue z;
    VkImageSubresourceRange sr = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, VK_REMAINING_ARRAY_LAYERS};
    vt->magic = 0x56544558; vt->fmt = VK_FORMAT_R8G8B8A8_UNORM; vt->aspect = VK_IMAGE_ASPECT_COLOR_BIT; vt->w = vt->h = vt->d = 1; vt->levels = 1; vt->layers = (int)layers; vt->samples = 1;
    ci.imageType = type; ci.format = vt->fmt; ci.extent.width = ci.extent.height = ci.extent.depth = 1; ci.mipLevels = 1; ci.arrayLayers = layers; ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT; ci.flags = flags;
    VKC(vkCreateImage(V.device, &ci, NULL, &vt->img));
    vkGetImageMemoryRequirements(V.device, vt->img, &rq);
    vt->mem = vmem_alloc(rq, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
    VKC(vkBindImageMemory(V.device, vt->img, vt->mem.mem, vt->mem.off));
    vt_layout(vt, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    memset(&z, 0, sizeof z);
    vkCmdClearColorImage(R.cmd, vt->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &z, 1, &sr);
    vt_layout(vt, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    vt->next = g_vtex_all; if (g_vtex_all) g_vtex_all->prev = vt; g_vtex_all = vt;
    return vt;
}
static VkImageView dummy_view(VTex *vt, VkImageViewType type, uint32_t layers) {
    VkImageViewCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    VView *n = calloc(1, sizeof *n);
    ci.image = vt->img; ci.viewType = type; ci.format = vt->fmt; ci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT; ci.subresourceRange.levelCount = 1; ci.subresourceRange.layerCount = layers;
    VKC(vkCreateImageView(V.device, &ci, NULL, &n->view));
    n->vtype = 100 + (int)type; n->next = vt->views; vt->views = n;
    return n->view;
}
/* ---------------------------------------------------------------- M4: pipelines made before they are needed (design section 5, step 1)
 * At start the worker threads read ..\cache\vk\pipes.bin and make every pipeline listed there (stages from their records and
 * SPIR-V files, pipelines through the driver's pipeline cache kept in ..\cache\vk\pipelines_<gpu>.bin). The render thread
 * waits for them before it replays its first batch, so the tables are never shared with a running worker. */
#if 0   /* SUPERSEDED by nvn_vk_m4.c (session 3's start-up workers) */
static HANDLE g_pw_thread[16];
static int g_pw_nthread, g_pw_n, g_pw_waited;
static PipeRec *g_pw_rec;
static volatile LONG g_pw_next;
static LONG64 g_pw_t0, g_pw_t1;
static char g_pcache_path[160];
static VStage *pw_stage(int s, uint64_t h) {      /* g_sh_lock held */
    for (VStage *v = g_vstage[h & 4095]; v; v = v->next) if (v->h == h && v->stage == s) return v;
    VStage *v = vstage_from_rec(s, h);
    if (v) InterlockedIncrement64(&g_pw_stages);
    return v;
}
static DWORD WINAPI pw_main(void *arg) {
    (void)arg;
    for (;;) {
        LONG i = InterlockedIncrement(&g_pw_next) - 1;
        if (i >= g_pw_n) break;
        PipeRec *r = &g_pw_rec[i];
        EnterCriticalSection(&g_sh_lock);
        VStage *vs = pw_stage(r->compute ? 5 : 0, r->vs_h), *fs = r->fs_h ? pw_stage(1, r->fs_h) : NULL;
        LeaveCriticalSection(&g_sh_lock);
        if (!vs || (r->fs_h && !fs)) { InterlockedIncrement64(&g_pw_failed); continue; }      /* a stage record or SPIR-V file is gone: made at the draw as on a first run */
        if (r->compute) { compute_pipe_make(vs); InterlockedIncrement64(&g_pw_pipes); continue; }
        double ms;
        r->k.vs = vs->id; r->k.fs = fs ? fs->id : 0;
        Pipe *p = pipe_make(&r->k, vs, fs, &ms);
        uint64_t h = fnv(0xcbf29ce484222325ULL, &r->k, sizeof r->k);
        EnterCriticalSection(&g_sh_lock);
        p->next = g_pipes[h & 1023]; g_pipes[h & 1023] = p;
        LeaveCriticalSection(&g_sh_lock);
        InterlockedIncrement64(&g_pw_pipes);
    }
    InterlockedExchange64(&g_pw_t1, tk());
    return 0;
}
static int piperec_cmp(const void *a, const void *b) { return memcmp(a, b, sizeof(PipeRec)); }
static void prewarm_start(void) {
    InitializeCriticalSection(&g_sh_lock);
    {   /* the driver's pipeline cache, ours on disk: keyed by GPU and driver version (the driver checks its own header too) */
        VkPipelineCacheCreateInfo ci = {VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
        void *data = NULL;
        snprintf(g_pcache_path, sizeof g_pcache_path, "../cache/vk/pipelines_%04x_%04x_%08x.bin", (unsigned)V.props.vendorID, (unsigned)V.props.deviceID, (unsigned)V.props.driverVersion);
        FILE *fp = fopen(g_pcache_path, "rb");
        if (fp) { fseek(fp, 0, SEEK_END); long n = ftell(fp); fseek(fp, 0, SEEK_SET); if (n > 0 && (data = malloc((size_t)n)) && fread(data, 1, (size_t)n, fp) == (size_t)n) { ci.initialDataSize = (size_t)n; ci.pInitialData = data; } fclose(fp); }
        if (vkCreatePipelineCache(V.device, &ci, NULL, &g_pcache) != VK_SUCCESS) { ci.initialDataSize = 0; ci.pInitialData = NULL; VKC(vkCreatePipelineCache(V.device, &ci, NULL, &g_pcache)); }
        printf("nvn_vk: pipeline cache %s: %llu KB read\n", g_pcache_path, (unsigned long long)(ci.initialDataSize >> 10));
        free(data);
    }
    if (getenv("SSBU_VK_PREWARM") && !atoi(getenv("SSBU_VK_PREWARM"))) { printf("nvn_vk: SSBU_VK_PREWARM=0: no pipeline is made ahead\n"); return; }
    FILE *fp = fopen("../cache/vk/pipes.bin", "rb");
    if (!fp) { printf("nvn_vk: no ../cache/vk/pipes.bin: a first run on this PC, every pipeline is made at the draw that first needs it\n"); return; }
    fseek(fp, 0, SEEK_END); long n = ftell(fp); fseek(fp, 0, SEEK_SET);
    g_pw_rec = malloc((size_t)n + 1);
    g_pw_n = (int)(fread(g_pw_rec, sizeof(PipeRec), (size_t)n / sizeof(PipeRec), fp));
    fclose(fp);
    int kept = 0;
    qsort(g_pw_rec, (size_t)g_pw_n, sizeof(PipeRec), piperec_cmp);
    for (int i = 0; i < g_pw_n; i++) if (g_pw_rec[i].magic == PIPEREC_MAGIC && (!kept || memcmp(&g_pw_rec[kept - 1], &g_pw_rec[i], sizeof(PipeRec)))) g_pw_rec[kept++] = g_pw_rec[i];
    g_pw_n = kept;
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    g_pw_nthread = (int)si.dwNumberOfProcessors - 2;
    if (g_pw_nthread < 1) g_pw_nthread = 1;
    if (g_pw_nthread > 16) g_pw_nthread = 16;
    if (getenv("SSBU_VK_WORKERS") && atoi(getenv("SSBU_VK_WORKERS")) > 0 && atoi(getenv("SSBU_VK_WORKERS")) <= 16) g_pw_nthread = atoi(getenv("SSBU_VK_WORKERS"));
    g_pw_t0 = tk();
    for (int i = 0; i < g_pw_nthread; i++) g_pw_thread[i] = CreateThread(NULL, 0, pw_main, NULL, 0, NULL);
    printf("nvn_vk: %d pipelines listed in ../cache/vk/pipes.bin: %d worker threads make them now\n", g_pw_n, g_pw_nthread);
}
static void prewarm_wait(void) {                   /* render thread, before its first batch */
    if (g_pw_waited) return;
    g_pw_waited = 1;
    if (!g_pw_nthread) return;
    LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
    LONG64 t0 = tk();
    WaitForMultipleObjects((DWORD)g_pw_nthread, g_pw_thread, TRUE, INFINITE);
    for (int i = 0; i < g_pw_nthread; i++) CloseHandle(g_pw_thread[i]);
    printf("nvn_vk: pipelines made ahead: %lld of %d listed (%lld stages from their records, %lld entries without their stage files) in %.0f ms on %d threads; the first batch waited %.0f ms for them\n",
           (long long)g_pw_pipes, g_pw_n, (long long)g_pw_stages, (long long)g_pw_failed, (double)(g_pw_t1 - g_pw_t0) * 1000.0 / (double)fq.QuadPart, g_pw_nthread, (double)(tk() - t0) * 1000.0 / (double)fq.QuadPart);
    fflush(stdout);
    free(g_pw_rec); g_pw_rec = NULL;
}
static void pcache_save(void) {
    size_t n = 0;
    if (!g_pcache || vkGetPipelineCacheData(V.device, g_pcache, &n, NULL) != VK_SUCCESS || !n) return;
    void *data = malloc(n);
    if (data && vkGetPipelineCacheData(V.device, g_pcache, &n, data) == VK_SUCCESS) {
        char tmp[176];
        snprintf(tmp, sizeof tmp, "%s.tmp", g_pcache_path);
        FILE *fp = fopen(tmp, "wb");
        if (fp) { fwrite(data, 1, n, fp); fclose(fp); MoveFileExA(tmp, g_pcache_path, MOVEFILE_REPLACE_EXISTING); printf("nvn_vk: pipeline cache saved: %llu KB\n", (unsigned long long)(n >> 10)); }
    }
    free(data);
}
#endif
#include "nvn_vk_wd.c"                             /* session 12: the freeze watchdog (wd_start / wd_stop) */
#include "nvn_vk_dq.c"                             /* 2027-01-02: the driver thread (dq_init, dq_frame) */
static void vkd_init(void) {
#define X(n) n = (PFN_##n)vkGetDeviceProcAddr(V.device, #n); if (!n) vkd_fail("the device has no " #n);
    VKD(X)
#undef X
    vkCmdSetVertexInputEXT = (PFN_vkCmdSetVertexInputEXT)vkGetDeviceProcAddr(V.device, "vkCmdSetVertexInputEXT");
    vkCmdBindVertexBuffers2 = (PFN_vkCmdBindVertexBuffers2)vkGetDeviceProcAddr(V.device, "vkCmdBindVertexBuffers2");
    if (!D.has_vids && !vkCmdBindVertexBuffers2) vkd_fail("the device has neither VK_EXT_vertex_input_dynamic_state nor vkCmdBindVertexBuffers2");
    if (D.has_push) { vkCmdPushDescriptorSetKHR = (PFN_vkCmdPushDescriptorSetKHR)vkGetDeviceProcAddr(V.device, "vkCmdPushDescriptorSetKHR"); if (!vkCmdPushDescriptorSetKHR) D.has_push = 0; }
    if (D.has_fault) { vkGetDeviceFaultInfoEXT = (PFN_vkGetDeviceFaultInfoEXT)vkGetDeviceProcAddr(V.device, "vkGetDeviceFaultInfoEXT"); D.has_fault = vkGetDeviceFaultInfoEXT != NULL; }
    if (D.has_ckpt) {
        vkCmdSetCheckpointNV = (PFN_vkCmdSetCheckpointNV)vkGetDeviceProcAddr(V.device, "vkCmdSetCheckpointNV"); vkGetQueueCheckpointDataNV = (PFN_vkGetQueueCheckpointDataNV)vkGetDeviceProcAddr(V.device, "vkGetQueueCheckpointDataNV");
        D.has_ckpt = vkCmdSetCheckpointNV && vkGetQueueCheckpointDataNV;
    }
    printf("nvn_vk: device loss report: fault information %s, a marker before most commands %s\n", D.has_fault ? "yes (VK_EXT_device_fault)" : "no", D.has_ckpt ? "YES (SSBU_VK_CHECKPOINTS=1)" : "no (SSBU_VK_CHECKPOINTS=1)");
    if (D.has_eds3) {
#define X3(n) n = (PFN_##n)vkGetDeviceProcAddr(V.device, #n); if (!n) vkd_fail("the device has VK_EXT_extended_dynamic_state3 but no " #n);
        X3(vkCmdSetColorBlendEnableEXT) X3(vkCmdSetColorBlendEquationEXT) X3(vkCmdSetColorWriteMaskEXT) X3(vkCmdSetPolygonModeEXT) X3(vkCmdSetAlphaToCoverageEnableEXT) X3(vkCmdSetSampleMaskEXT)
        if (D.f2.features.depthClamp) { X3(vkCmdSetDepthClampEnableEXT) }
#undef X3
    }
    printf("nvn_vk: descriptors: buffers (set 0) %s, textures (set 1) one set per distinct binding list per command buffer\n", D.has_push ? "pushed (VK_KHR_push_descriptor)" : "one allocated set per draw");
    dq_init();                                     /* (after the last function pointer) */
    vkGetPhysicalDeviceMemoryProperties(V.gpu, &D.mp);
    for (int i = 0; i < NSLOT; i++) {
        VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        ai.commandPool = V.pool; ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; ai.commandBufferCount = 1;
        VKC(vkAllocateCommandBuffers(V.device, &ai, &R.slot[i].cmd));
        VKC(vkCreateFence(V.device, &fi, NULL, &R.slot[i].fence));
    }
    R.ring_size = 256ull << 20;
    {   const char *e = getenv("SSBU_VK_RINGMB");      /* TEST: a smaller ring (64..256 MB) wraps more often */
        int mb = e ? atoi(e) : 0;
        if (mb >= 64 && mb < 256) R.ring_size = (uint64_t)mb << 20; }
    R.ring = vbuf_new(R.ring_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, &R.ring_mem);      /* TRANSFER_DST: cb_assemble */
    R.zero = vbuf_new(65536 + 64, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &R.zero_mem);
    memset(R.zero_mem.map, 0, 65536 + 64);
    { float f1 = 1.0f; uint32_t i1 = 1; memcpy((uint8_t *)R.zero_mem.map + 65536 + 12, &f1, 4); memcpy((uint8_t *)R.zero_mem.map + 65536 + 28, &i1, 4); }
    R.gen = 1; R.point_size = 1.0f; R.line_width = 1.0f; R.drange[1] = 1.0f; R.sample_mask = 0xffffffffu; R.chanmask = 0xffffffffu; R.logic = 3; R.poly[2] = 2; R.poly[1] = 1;
    R.svmask[0] = R.svmask[1] = R.swmask[0] = R.swmask[1] = 0xff; R.ds = 0x10 * 2;
    for (int i = 0; i < 8; i++) { R.blend[i][0] = 2; R.blend[i][1] = 1; R.blend[i][2] = 2; R.blend[i][3] = 1; R.blend[i][4] = 1; R.blend[i][5] = 1; }
    if ((nvn_front_clip_modes() & 0xff) != 1) nvn_vk_missing("a window origin other than upper left (nvnDeviceSetWindowOriginMode)");      /* depth -1..1: the vertex stages remap z (MxIn.depth_m1) */
    cmd_begin();
    g_dummy.d2 = dummy_image(VK_IMAGE_TYPE_2D, 6, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT); g_dummy.d1 = dummy_image(VK_IMAGE_TYPE_1D, 1, 0); g_dummy.d3 = dummy_image(VK_IMAGE_TYPE_3D, 1, 0);
    g_dummy.v[DIM_1D] = dummy_view(g_dummy.d1, VK_IMAGE_VIEW_TYPE_1D, 1); g_dummy.v[DIM_1DA] = dummy_view(g_dummy.d1, VK_IMAGE_VIEW_TYPE_1D_ARRAY, 1);
    g_dummy.v[DIM_2D] = dummy_view(g_dummy.d2, VK_IMAGE_VIEW_TYPE_2D, 1); g_dummy.v[DIM_2DA] = dummy_view(g_dummy.d2, VK_IMAGE_VIEW_TYPE_2D_ARRAY, 1);
    g_dummy.v[DIM_CUBE] = dummy_view(g_dummy.d2, VK_IMAGE_VIEW_TYPE_CUBE, 6); g_dummy.v[DIM_CUBEA] = D.f2.features.imageCubeArray ? dummy_view(g_dummy.d2, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY, 6) : g_dummy.v[DIM_CUBE];
    g_dummy.v[DIM_3D] = dummy_view(g_dummy.d3, VK_IMAGE_VIEW_TYPE_3D, 1);
    {   /* a texture bound without a sampler: the texture's own OpenGL parameters (nearest, nearest mip, repeat) */
        VkSamplerCreateInfo ci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        ci.maxLod = 1000.0f; ci.addressModeU = ci.addressModeV = ci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        VKC(vkCreateSampler(V.device, &ci, NULL, &g_smp_default));
    }
    cmd_wait_all();
    CreateDirectoryA("../cache/vk", NULL);
#ifndef __APPLE__
    if (!D.has_vids) nvk_vl_load();                /* V_novids: the layout numbers of pipes_novi.bin, before the prewarm reads it */
#endif
    prewarm_start();
    /* PR #33, SSBU_VK_PREWARM_BENCH=1 (a measurement, tests\prewarm_bench.py): the prewarm of pipes.bin alone, read-only; the
     * process ends here, before the watchdog, the preparation and the game: no cache is written */
    if (getenv("SSBU_VK_PREWARM_BENCH") && atoi(getenv("SSBU_VK_PREWARM_BENCH"))) {
        prewarm_wait();
        printf("nvn_vk_prewarm_bench: complete; no game started, no cache saved\n");
        fflush(stdout); ExitProcess(0);
    }
    wd_start();
    printf("nvn_vk: drawing part ready: %d command buffers in flight, stream ring %llu MB, %u memory types; debug checks %s\n", NSLOT, (unsigned long long)(R.ring_size >> 20), (unsigned)D.mp.memoryTypeCount, D.debug ? "on" : "off (SSBU_VK_DEBUG=1)");
    if (wide_on()) printf("nvn_vk: widescreen: %.3f:1, the screen-sized targets %.3f times as wide as the game's (Vulkan)\n", 16.0f / 9.0f * vk_wide_k(), (double)vk_wide_k());
    if (RS_ON) printf("nvn_vk_scale: internal resolution scale %.3f (%s): screen-class targets are made at %d x %d instead of 1920 x 1080; fragment stages are another translation\n",
                      (double)rs_scale(), getenv("SSBU_VK_SCALE") ? "SSBU_VK_SCALE" : "graphics.ini", (int)(1920.0f * rs_scale() + 0.5f), (int)(1080.0f * rs_scale() + 0.5f));
    if (rs_scale() > 1.0f) {                       /* PR #8 review: above 1.0 the scaled targets take scale^2 times their memory; a failed allocation is fatal */
        VkDeviceSize heap = 0;
        for (uint32_t i = 0; i < D.mp.memoryHeapCount; i++) if ((D.mp.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) && D.mp.memoryHeaps[i].size > heap) heap = D.mp.memoryHeaps[i].size;
        printf("nvn_vk_scale: supersampling (scale above 1.0, at most %.1f): the screen-class targets take %.1f times their memory at 1.0 (the device's largest local heap: %llu MB; what they took is printed at exit); a GPU with little memory may stop at an allocation\n",
               (double)RS_MAX, (double)(rs_scale() * rs_scale()), (unsigned long long)(heap >> 20));
    }
    fflush(stdout);
}
static int frstat_cmp(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return x < y ? -1 : x > y; }
/* Session 9: battle frames only (dispatches and more than 120 draws: the fight and the result screen's fighters); the first 30 are left out (their buffers were recorded
 * while the stage was still being set up). GPU ms = sum of the spans of the frame's command buffers (SSBU_VK_GPUTIME=1). */
static void frstat_report(void) {
    static float g[FRSTAT_N], w[FRSTAT_N];
    int n = 0, seen = 0, slow = 0;
    double wsum = 0, gsum = 0;
    for (int f = 0; f < FRSTAT_N; f++) {
        if (!g_fr_fight[f] || seen++ < 30) continue;
        g[n] = g_fr_gpu[f]; w[n] = g_fr_wall[f]; wsum += w[n]; gsum += g[n]; if (w[n] > 33.4f) slow++; n++;
    }
    if (n < 100) return;
    qsort(g, (size_t)n, sizeof g[0], frstat_cmp); qsort(w, (size_t)n, sizeof w[0], frstat_cmp);
    printf("nvn_vk_gpu_fight: %d battle frames: GPU ms per frame median %.2f, p99 %.2f, max %.2f, mean %.2f%s | time between presents: median %.2f ms, p99 %.2f, max %.2f, %d frames over 33.4 ms | %.1f frames per second over the battle\n",
           n, (double)g[n / 2], (double)g[n * 99 / 100], (double)g[n - 1], gsum / n, g_ts_on > 0 ? "" : " (SSBU_VK_GPUTIME not set: no GPU times)",
           (double)w[n / 2], (double)w[n * 99 / 100], (double)w[n - 1], slow, wsum > 0 ? 1000.0 * n / wsum : 0.0);
    {   LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
        printf("nvn_vk_first: %lld battle frames, %lld of them over 20 ms between presents | frames in which a pipeline was drawn for the first time: %lld (%lld pipelines: %lld linked at the draw from ready stage libraries, %lld compiled or waited for, %lld in a pass signature never seen; %.2f ms in all making them) | of those frames over 20 ms: %lld (%lld of them also made or read a texture at its use)\n",
               (long long)g_fu_fight_frames, (long long)g_fu_fight_slow, (long long)g_fu_frames, (long long)g_fu_total, (long long)g_fu_linked, (long long)g_fu_made, (long long)g_fu_newsig, (double)g_fu_tk * 1000.0 / (double)fq.QuadPart, (long long)g_fu_slow, (long long)g_fu_slow_tex);
    }
    if (g_pt_on > 0 && g_pt_frames) {             /* SSBU_VK_PASSTIME */
        double tot = 0;
        for (int k = 0; k < g_pt_nkind; k++) tot += g_pt_ns[k];
        printf("nvn_vk_pass: %lld frames with fighters, %.2f ms of GPU time per frame in marked segments; per kind (in the order of first use):\n", (long long)g_pt_frames, tot / 1e6 / (double)g_pt_frames);
        for (int k = 0; k < g_pt_nkind; k++) {
            PtKind *q = &g_pt_kind[k];
            char name[160];
            if (q->what == 1) snprintf(name, sizeof name, "compute dispatches");
            else if (q->what == 2) snprintf(name, sizeof name, "present blit to the window %dx%d (and what follows it)", q->w, q->h);
            else snprintf(name, sizeof name, "pass %dx%d, %d colour (format 0x%x)%s%s", q->w, q->h, q->ncol, q->cf, q->depth ? " + depth" : "", q->win ? ", WINDOW TEXTURE" : "");
            printf("nvn_vk_pass:   %6.3f ms per frame (%4.1f %%), %5.1f segments and %6.1f draws per frame: %s\n", g_pt_ns[k] / 1e6 / (double)g_pt_frames, tot > 0 ? 100.0 * g_pt_ns[k] / tot : 0.0, (double)g_pt_cnt[k] / (double)g_pt_frames, (double)g_pt_draws[k] / (double)g_pt_frames, name);
        }
    }
}
static void vkd_shutdown(void) {
    wd_stop();
    if (!R.ring) return;
    if (ringoff_check() || cbnegring_check())
        printf("nvn_vk_check: self-check modes RINGOFF=%d CBNEGRING=%d: %lld ring-offset hits re-probed, %lld cached-offset hits byte-verified; no divergence\n",
               ringoff_mode(), cbnegring_mode(), (long long)g_ringoff_checked, (long long)g_cbnegring_checked);
    texdiag_report("shutdown totals");
    {   LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
        double k = 1000.0 / (double)fq.QuadPart;
        printf("nvn_vk_tex: textures made ahead of their first use: %lld (%.0f MB, %.0f ms in all, at most %.1f ms after one present); made or read at their use: %lld times, %.0f ms (of them in fight frames: %lld, %.0f ms)\n",
               (long long)g_ta_n, (double)g_ta_bytes / 1048576.0, (double)g_ta_tk * k, (double)g_ta_max_tk * k, (long long)g_late_n, (double)g_late_tk * k, (long long)g_late_fight_n, (double)g_late_fight_tk * k);
        if (g_acd_levels) printf("nvn_vk_tex: ASTC levels decoded on the GPU: %lld parts in %lld dispatches\n", (long long)g_acd_levels, (long long)g_acd_dispatches);
    }
    frstat_report();
    pass_why_report();
    if (RS_ON && rs_ui_native()) printf("nvn_vk_scale: SSBU_VK_UI_NATIVE=1: the window's textures are kept at the game's size; passes with such a colour target and a SCALED depth target (drawn without depth): %lld\n", (long long)g_rs_mixed);
    if (RSX_ON) printf("nvn_vk_scale: resolution scale %.3f%s: %lld images made scaled, %lld fragment stages translated in this run for it (%lld of them read the pixel position, %lld fetch texels by integer position), %lld uploads into and %lld read-backs from a scaled image, %lld copies / blits touching one\n",
                      (double)rs_scale(), wide_on() ? " + widescreen" : "", (long long)g_rs_images, (long long)g_rs_stages, (long long)g_rs_fcs, (long long)g_rs_tf, (long long)g_rs_up, (long long)g_rs_down, (long long)g_rs_blits);
    if (RSX_ON) printf("nvn_vk_scale: the scaled images made took %.0f MB of device memory in all\n", (double)g_rs_bytes / 1048576.0);      /* PR #8 review */
    if (RS_ON && rs_scale() > 1.0f) printf("nvn_vk_scale: supersampling: %lld 2:1 reduction steps at the present (rs_reduce, PR #8), %lld presents without them (format cannot be blitted linearly)\n", (long long)g_rs_reduce_steps, (long long)g_rs_reduce_skipped);
    m4_stop();
    pcache_save();
    if (g_pcache) { vkDestroyPipelineCache(V.device, g_pcache, NULL); g_pcache = NULL; }
    for (int i = 0; i < NSLOT; i++) slot_wait(&R.slot[i]);
    R.done = ~0ull; garbage_collect();
    while (g_vtex_all) { VTex *vt = g_vtex_all; if (vt->t) vt->t->vk = NULL; vt_destroy(vt); }
    for (int i = 0; i < 1024; i++) for (Pipe *p = g_pipes[i], *n; p; p = n) { n = p->next; vkDestroyPipeline(V.device, p->p, NULL); if (p->p_fast) vkDestroyPipeline(V.device, p->p_fast, NULL); if (!p->libbed) { vkDestroyPipelineLayout(V.device, p->layout, NULL); vkDestroyDescriptorSetLayout(V.device, p->dl[0], NULL); vkDestroyDescriptorSetLayout(V.device, p->dl[1], NULL); } free(p); }
    gpl_destroy();
    for (int i = 0; i < 8; i++) for (int k = 0; k < 2; k++) if (g_sem[i][k]) { vkDestroySemaphore(V.device, g_sem[i][k], NULL); g_sem[i][k] = NULL; }
    for (int i = 0; i < 16; i++) if (g_sem_img[i]) { vkDestroySemaphore(V.device, g_sem_img[i], NULL); g_sem_img[i] = NULL; }
    fl_shutdown();
    for (int i = 0; i < g_bcpool_n; i++) {        /* the compressed render targets' scratches and buffer, bc_decode.comp's objects (memory: the blocks, below) */
        VTex *sh = g_bcpool[i].sh;
        for (VView *v = sh->views, *n; v; v = n) { n = v->next; vkDestroyImageView(V.device, v->view, NULL); free(v); }
        vkDestroyImage(V.device, sh->img, NULL); free(sh);
    }
    g_bcpool_n = g_bcpend_n = 0;
    if (g_bcbuf) { vkDestroyBuffer(V.device, g_bcbuf, NULL); g_bcbuf = NULL; }
    if (g_bcd_pipe) { vkDestroyPipeline(V.device, g_bcd_pipe, NULL); vkDestroyPipelineLayout(V.device, g_bcd_pl, NULL); vkDestroyDescriptorSetLayout(V.device, g_bcd_dl, NULL); vkDestroyBuffer(V.device, g_bcd_buf, NULL); g_bcd_pipe = NULL; }
    if (g_acd_pipe) { vkDestroyPipeline(V.device, g_acd_pipe, NULL); vkDestroyPipelineLayout(V.device, g_acd_pl, NULL); vkDestroyDescriptorSetLayout(V.device, g_acd_dl, NULL); vkDestroyBuffer(V.device, g_acd_buf, NULL); g_acd_pipe = NULL; }
    if (g_ovl.made) { vkDestroyImage(V.device, g_ovl.img, NULL); g_ovl.made = 0; }      /* the progress bar's image; its memory goes with the blocks */
    for (int i = 0; i < 256; i++) if (g_cb[i].buf) { vkDestroyBuffer(V.device, g_cb[i].buf, NULL); g_cb[i].buf = NULL; g_cb[i].state = 0; }
    g_cb_live = g_cb_pending = g_ncdisp = 0; g_live_n = 0; g_live_ver++;
    for (int i = 0; i < 4096; i++) for (VStage *v = g_vstage[i], *n; v; v = n) {
        n = v->next;
        if (v->cp) { vkDestroyPipeline(V.device, v->cp, NULL); vkDestroyPipelineLayout(V.device, v->cl, NULL); vkDestroyDescriptorSetLayout(V.device, v->cdl[0], NULL); vkDestroyDescriptorSetLayout(V.device, v->cdl[1], NULL); }
        if (v->mod) vkDestroyShaderModule(V.device, v->mod, NULL);
        free(v);
    }
    for (int i = 0; i < g_nsmp; i++) vkDestroySampler(V.device, g_smp[i].s, NULL);
    vkDestroySampler(V.device, g_smp_default, NULL);
    if (g_ts_pool) { vkDestroyQueryPool(V.device, g_ts_pool, NULL); g_ts_pool = NULL; g_ts_on = 0; }
    for (int i = 0; i < NSLOT; i++) {
        for (int k = 0; k < R.slot[i].npool; k++) vkDestroyDescriptorPool(V.device, R.slot[i].pool[k], NULL);
        for (int w = 0; w < 2; w++) {
            UBin *u = &g_ub[i][w];
            for (int k = 0; k < u->npool; k++) vkDestroyDescriptorPool(V.device, u->pool[k], NULL);
            free(u->set);
        }
        vkDestroyFence(V.device, R.slot[i].fence, NULL);
    }
    vkDestroyBuffer(V.device, R.ring, NULL); vkDestroyBuffer(V.device, R.zero, NULL);
    for (int b = 0; b < g_nblk; b++) if (g_blk[b]) { vkFreeMemory(V.device, g_blk[b]->mem, NULL); free(g_blk[b]); g_blk[b] = NULL; }
    R.ring = NULL;
    printf("nvn_vk: drawing part shut down: %lld images, %lld pipelines, %lld shader modules, %d samplers destroyed; %lld bytes of block space lost to fragmentation records\n", (long long)R.images, (long long)R.pipelines, (long long)R.modules, g_nsmp, (long long)g_mem_leak);
}
