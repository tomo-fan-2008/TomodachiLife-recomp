/* THE DRIVER THREAD (2027-01-02). #included by nvn_vk_draw.c.
 *
 * A busy island frame is 4,500-5,000 draws, replayed by one thread: about 21 ms, a fifth of it inside the Vulkan driver
 * (recording commands, writing descriptor sets, submitting). None of those calls gives anything back, so the render thread
 * only writes them down, with a copy of everything they point to, and this thread makes them, in the same order.
 *
 * How: vkd_init calls dq_init last; it keeps the driver's function pointers (r_*) and puts functions of the same type in
 * their place (q_*), so the code that records commands does not know about it. One ring, one writer (the render thread), one
 * reader: the writer publishes its position every DQ_STEP bytes and wherever somebody may wait for the result.
 *
 * What is NOT queued runs at once on the calling thread, as before: creating and destroying objects, memory, allocating and
 * resetting descriptor pools. That is allowed while this thread records (an object is destroyed when the submission that
 * used it last has finished on the GPU, and that submission left this queue long before). Calls that give something back or
 * need the queue or the command pool for themselves wait until the ring is empty (dq_drain): present, wait for idle,
 * allocating command buffers, destroying the pool or the device. Waiting for a fence only publishes: the submission that
 * signals it is on its way.
 *
 * SSBU_VK_DRVTHREAD=0: off, 1: on, 2: on and off in turns of 300 frames (A/B in one run). Default: on with 6 or more
 * logical processors on Windows; off elsewhere, where it has not been run yet. */
#define DQ_SIZE (32u << 20)
#define DQ_STEP 2048
typedef void (*DqFn)(const void *);
typedef struct { DqFn x; uint64_t size; } DqHead;      /* 16 bytes; the call's data follows, 16 byte aligned */
static uint8_t *g_dq;
static uint64_t g_dq_w, g_dq_pub;                  /* writer: where it writes, what it has published */
static struct { __declspec(align(64)) volatile LONG64 head; __declspec(align(64)) volatile LONG64 tail; __declspec(align(64)) volatile LONG asleep; } g_dqs;
static uint64_t g_dq_room;                         /* writer: the reader's position it saw last */
static HANDLE g_dq_ev;
static DWORD g_dq_tid;                             /* the writer: the render thread */
static int g_dq_on, g_dq_direct = 1, g_dq_mode;    /* direct: the calls go straight to the driver (off, or the odd turns of =2) */
static LONG64 g_dq_full;                           /* the ring was full (the writer waited) */

static void dq_pause(unsigned *n) { if (++*n < 4000) YieldProcessor(); else SwitchToThread(); }
static void dq_publish(void) {
    if (g_dq_pub == g_dq_w) return;
    g_dq_pub = g_dq_w;
    InterlockedExchange64(&g_dqs.head, (LONG64)g_dq_w);      /* (a full barrier: the reader says it sleeps, then looks at head again) */
    if (g_dqs.asleep && InterlockedExchange(&g_dqs.asleep, 0)) SetEvent(g_dq_ev);
}
static void dq_drain(void) {                       /* everything written down has been done */
    if (!g_dq_on || GetCurrentThreadId() != g_dq_tid) return;
    dq_publish();
    for (unsigned n = 0; (uint64_t)g_dqs.tail != g_dq_w; ) dq_pause(&n);
}
static void dq_push(void) { if (g_dq_on && GetCurrentThreadId() == g_dq_tid) dq_publish(); }      /* before a wait for a fence */
static void dq_wrap(const void *p) { (void)p; }
static void *dq_put(DqFn x, size_t bytes) {
    uint64_t need = sizeof(DqHead) + ((bytes + 15) & ~(size_t)15), at = g_dq_w & (DQ_SIZE - 1);
    uint64_t skip = at + need > DQ_SIZE ? DQ_SIZE - at : 0;
    if (g_dq_w + skip + need - g_dq_room > DQ_SIZE) {
        for (unsigned n = 0; g_dq_w + skip + need - (g_dq_room = (uint64_t)g_dqs.tail) > DQ_SIZE; ) { if (!n) { g_dq_full++; dq_publish(); } dq_pause(&n); }
    }
    if (skip) { DqHead *h = (DqHead *)(g_dq + at); h->x = dq_wrap; h->size = skip; g_dq_w += skip; at = 0; }
    DqHead *h = (DqHead *)(g_dq + at);
    h->x = x; h->size = need;
    return h + 1;
}
static void dq_done(void) {                        /* the entry dq_put gave is filled in */
    g_dq_w += ((DqHead *)(g_dq + (g_dq_w & (DQ_SIZE - 1))))->size;
    if (g_dq_w - g_dq_pub >= DQ_STEP) dq_publish();
}
static DWORD WINAPI dq_thread(LPVOID arg) {
    (void)arg;
    uint64_t at = 0, told = 0;
    { void os_name_this_thread(const char *); os_name_this_thread("vk driver"); }
    { void display_perf_host_thread(void); display_perf_host_thread(); }      /* as the render thread: performance cores the game's threads do not hold */
    for (;;) {
        uint64_t head = (uint64_t)g_dqs.head;
        for (int spin = 0; head == at; head = (uint64_t)g_dqs.head) {
            if (++spin < 20000) { YieldProcessor(); continue; }      /* (a few hundred us: the gaps inside a frame) */
            InterlockedExchange(&g_dqs.asleep, 1);
            if ((uint64_t)g_dqs.head == at) WaitForSingleObject(g_dq_ev, INFINITE);
            InterlockedExchange(&g_dqs.asleep, 0);
            spin = 0;
        }
        MemoryBarrier();
        while (at != head) {
            const DqHead *h = (const DqHead *)(g_dq + (at & (DQ_SIZE - 1)));
            const uint64_t size = h->size;
            h->x(h + 1);
            at += size;
            if (at - told >= 65536) { InterlockedExchange64(&g_dqs.tail, (LONG64)at); told = at; }      /* (for a writer that waits for room) */
        }
        InterlockedExchange64(&g_dqs.tail, (LONG64)at); told = at;
    }
}

/* ---------------------------------------------------------------- the calls
 * DQn: n plain arguments after the command buffer. DQA: first, count, array. */
#define DQ_BEGIN(name) static PFN_##name r_##name; static void x_##name(const void *v_) { const S_##name *p = v_;
#define DQ0(name) typedef struct { VkCommandBuffer c; } S_##name; DQ_BEGIN(name) r_##name(p->c); } \
    static void VKAPI_PTR q_##name(VkCommandBuffer c) { if (g_dq_direct) { r_##name(c); return; } S_##name *p = dq_put(x_##name, sizeof *p); p->c = c; dq_done(); }
#define DQ1(name, A) typedef struct { VkCommandBuffer c; A a; } S_##name; DQ_BEGIN(name) r_##name(p->c, p->a); } \
    static void VKAPI_PTR q_##name(VkCommandBuffer c, A a) { if (g_dq_direct) { r_##name(c, a); return; } S_##name *p = dq_put(x_##name, sizeof *p); p->c = c; p->a = a; dq_done(); }
#define DQ2(name, A, B) typedef struct { VkCommandBuffer c; A a; B b; } S_##name; DQ_BEGIN(name) r_##name(p->c, p->a, p->b); } \
    static void VKAPI_PTR q_##name(VkCommandBuffer c, A a, B b) { if (g_dq_direct) { r_##name(c, a, b); return; } S_##name *p = dq_put(x_##name, sizeof *p); p->c = c; p->a = a; p->b = b; dq_done(); }
#define DQ3(name, A, B, C) typedef struct { VkCommandBuffer c; A a; B b; C d; } S_##name; DQ_BEGIN(name) r_##name(p->c, p->a, p->b, p->d); } \
    static void VKAPI_PTR q_##name(VkCommandBuffer c, A a, B b, C d) { if (g_dq_direct) { r_##name(c, a, b, d); return; } S_##name *p = dq_put(x_##name, sizeof *p); p->c = c; p->a = a; p->b = b; p->d = d; dq_done(); }
#define DQ4(name, A, B, C, E) typedef struct { VkCommandBuffer c; A a; B b; C d; E e; } S_##name; DQ_BEGIN(name) r_##name(p->c, p->a, p->b, p->d, p->e); } \
    static void VKAPI_PTR q_##name(VkCommandBuffer c, A a, B b, C d, E e) { if (g_dq_direct) { r_##name(c, a, b, d, e); return; } S_##name *p = dq_put(x_##name, sizeof *p); p->c = c; p->a = a; p->b = b; p->d = d; p->e = e; dq_done(); }
#define DQ5(name, A, B, C, E, F) typedef struct { VkCommandBuffer c; A a; B b; C d; E e; F f; } S_##name; DQ_BEGIN(name) r_##name(p->c, p->a, p->b, p->d, p->e, p->f); } \
    static void VKAPI_PTR q_##name(VkCommandBuffer c, A a, B b, C d, E e, F f) { if (g_dq_direct) { r_##name(c, a, b, d, e, f); return; } S_##name *p = dq_put(x_##name, sizeof *p); p->c = c; p->a = a; p->b = b; p->d = d; p->e = e; p->f = f; dq_done(); }
#define DQA(name, T) typedef struct { VkCommandBuffer c; uint32_t first, n; T a[]; } S_##name; DQ_BEGIN(name) r_##name(p->c, p->first, p->n, p->a); } \
    static void VKAPI_PTR q_##name(VkCommandBuffer c, uint32_t first, uint32_t n, const T *a) { if (g_dq_direct) { r_##name(c, first, n, a); return; } \
        S_##name *p = dq_put(x_##name, sizeof *p + n * sizeof *a); p->c = c; p->first = first; p->n = n; memcpy(p->a, a, n * sizeof *a); dq_done(); }
DQ0(vkCmdEndRendering)
DQ2(vkCmdBindPipeline, VkPipelineBindPoint, VkPipeline)
DQA(vkCmdSetViewport, VkViewport)
DQA(vkCmdSetScissor, VkRect2D)
DQ3(vkCmdSetDepthBias, float, float, float)
DQ2(vkCmdSetStencilCompareMask, VkStencilFaceFlags, uint32_t)
DQ2(vkCmdSetStencilWriteMask, VkStencilFaceFlags, uint32_t)
DQ2(vkCmdSetStencilReference, VkStencilFaceFlags, uint32_t)
DQ1(vkCmdSetLineWidth, float)
DQ1(vkCmdSetCullMode, VkCullModeFlags)
DQ1(vkCmdSetFrontFace, VkFrontFace)
DQ1(vkCmdSetPrimitiveTopology, VkPrimitiveTopology)
DQ1(vkCmdSetDepthTestEnable, VkBool32)
DQ1(vkCmdSetDepthWriteEnable, VkBool32)
DQ1(vkCmdSetDepthCompareOp, VkCompareOp)
DQ1(vkCmdSetStencilTestEnable, VkBool32)
DQ5(vkCmdSetStencilOp, VkStencilFaceFlags, VkStencilOp, VkStencilOp, VkStencilOp, VkCompareOp)
DQ1(vkCmdSetDepthBiasEnable, VkBool32)
DQ1(vkCmdSetPrimitiveRestartEnable, VkBool32)
DQ1(vkCmdSetRasterizerDiscardEnable, VkBool32)
DQ3(vkCmdBindIndexBuffer, VkBuffer, VkDeviceSize, VkIndexType)
DQ4(vkCmdDraw, uint32_t, uint32_t, uint32_t, uint32_t)
DQ5(vkCmdDrawIndexed, uint32_t, uint32_t, uint32_t, int32_t, uint32_t)
DQ3(vkCmdDispatch, uint32_t, uint32_t, uint32_t)
DQ3(vkCmdResetQueryPool, VkQueryPool, uint32_t, uint32_t)
DQ3(vkCmdWriteTimestamp, VkPipelineStageFlagBits, VkQueryPool, uint32_t)
DQA(vkCmdSetColorBlendEnableEXT, VkBool32)
DQA(vkCmdSetColorBlendEquationEXT, VkColorBlendEquationEXT)
DQA(vkCmdSetColorWriteMaskEXT, VkColorComponentFlags)
DQ1(vkCmdSetPolygonModeEXT, VkPolygonMode)
DQ1(vkCmdSetAlphaToCoverageEnableEXT, VkBool32)
DQ1(vkCmdSetDepthClampEnableEXT, VkBool32)
DQ1(vkCmdSetCheckpointNV, const void *)

typedef struct { VkCommandBuffer c; float k[4]; } S_vkCmdSetBlendConstants;
DQ_BEGIN(vkCmdSetBlendConstants) r_vkCmdSetBlendConstants(p->c, p->k); }
static void VKAPI_PTR q_vkCmdSetBlendConstants(VkCommandBuffer c, const float k[4]) {
    if (g_dq_direct) { r_vkCmdSetBlendConstants(c, k); return; }
    S_vkCmdSetBlendConstants *p = dq_put(x_vkCmdSetBlendConstants, sizeof *p); p->c = c; memcpy(p->k, k, sizeof p->k); dq_done();
}
typedef struct { VkCommandBuffer c; VkSampleCountFlagBits s; VkSampleMask m; } S_vkCmdSetSampleMaskEXT;      /* (32 samples at most: one word) */
DQ_BEGIN(vkCmdSetSampleMaskEXT) r_vkCmdSetSampleMaskEXT(p->c, p->s, &p->m); }
static void VKAPI_PTR q_vkCmdSetSampleMaskEXT(VkCommandBuffer c, VkSampleCountFlagBits s, const VkSampleMask *m) {
    if (g_dq_direct) { r_vkCmdSetSampleMaskEXT(c, s, m); return; }
    S_vkCmdSetSampleMaskEXT *p = dq_put(x_vkCmdSetSampleMaskEXT, sizeof *p); p->c = c; p->s = s; p->m = *m; dq_done();
}
typedef struct { VkCommandBuffer c; VkPipelineLayout l; VkShaderStageFlags s; uint32_t off, n; uint32_t a[]; } S_vkCmdPushConstants;
DQ_BEGIN(vkCmdPushConstants) r_vkCmdPushConstants(p->c, p->l, p->s, p->off, p->n, p->a); }
static void VKAPI_PTR q_vkCmdPushConstants(VkCommandBuffer c, VkPipelineLayout l, VkShaderStageFlags s, uint32_t off, uint32_t n, const void *a) {
    if (g_dq_direct) { r_vkCmdPushConstants(c, l, s, off, n, a); return; }
    S_vkCmdPushConstants *p = dq_put(x_vkCmdPushConstants, sizeof *p + n); p->c = c; p->l = l; p->s = s; p->off = off; p->n = n; memcpy(p->a, a, n); dq_done();
}
typedef struct { VkCommandBuffer c; VkPipelineLayout l; VkPipelineBindPoint b; uint32_t first, n, nd; VkDescriptorSet a[]; } S_vkCmdBindDescriptorSets;      /* (the dynamic offsets behind the sets) */
DQ_BEGIN(vkCmdBindDescriptorSets) r_vkCmdBindDescriptorSets(p->c, p->b, p->l, p->first, p->n, p->a, p->nd, p->nd ? (const uint32_t *)(p->a + p->n) : NULL); }
static void VKAPI_PTR q_vkCmdBindDescriptorSets(VkCommandBuffer c, VkPipelineBindPoint b, VkPipelineLayout l, uint32_t first, uint32_t n, const VkDescriptorSet *a, uint32_t nd, const uint32_t *d) {
    if (g_dq_direct) { r_vkCmdBindDescriptorSets(c, b, l, first, n, a, nd, d); return; }
    S_vkCmdBindDescriptorSets *p = dq_put(x_vkCmdBindDescriptorSets, sizeof *p + n * sizeof *a + nd * 4);
    p->c = c; p->l = l; p->b = b; p->first = first; p->n = n; p->nd = nd; memcpy(p->a, a, n * sizeof *a); if (nd) memcpy(p->a + n, d, nd * 4); dq_done();
}
typedef struct { VkCommandBuffer c; uint32_t first, n; uint64_t a[]; } S_vkCmdBindVertexBuffers;      /* n buffers, n offsets */
DQ_BEGIN(vkCmdBindVertexBuffers) r_vkCmdBindVertexBuffers(p->c, p->first, p->n, (const VkBuffer *)p->a, p->a + p->n); }
static void VKAPI_PTR q_vkCmdBindVertexBuffers(VkCommandBuffer c, uint32_t first, uint32_t n, const VkBuffer *b, const VkDeviceSize *o) {
    if (g_dq_direct) { r_vkCmdBindVertexBuffers(c, first, n, b, o); return; }
    S_vkCmdBindVertexBuffers *p = dq_put(x_vkCmdBindVertexBuffers, sizeof *p + n * 16); p->c = c; p->first = first; p->n = n; memcpy(p->a, b, n * 8); memcpy(p->a + n, o, n * 8); dq_done();
}
typedef struct { VkCommandBuffer c; uint32_t first, n, sz, st; uint64_t a[]; } S_vkCmdBindVertexBuffers2;      /* buffers, offsets, sizes, strides */
DQ_BEGIN(vkCmdBindVertexBuffers2) r_vkCmdBindVertexBuffers2(p->c, p->first, p->n, (const VkBuffer *)p->a, p->a + p->n, p->sz ? p->a + 2 * p->n : NULL, p->st ? p->a + 3 * p->n : NULL); }
static void VKAPI_PTR q_vkCmdBindVertexBuffers2(VkCommandBuffer c, uint32_t first, uint32_t n, const VkBuffer *b, const VkDeviceSize *o, const VkDeviceSize *z, const VkDeviceSize *t) {
    if (g_dq_direct) { r_vkCmdBindVertexBuffers2(c, first, n, b, o, z, t); return; }
    S_vkCmdBindVertexBuffers2 *p = dq_put(x_vkCmdBindVertexBuffers2, sizeof *p + n * 32); p->c = c; p->first = first; p->n = n; p->sz = z != NULL; p->st = t != NULL;
    memcpy(p->a, b, n * 8); memcpy(p->a + n, o, n * 8); if (z) memcpy(p->a + 2 * n, z, n * 8); if (t) memcpy(p->a + 3 * n, t, n * 8); dq_done();
}
typedef struct { VkCommandBuffer c; uint32_t nb, na; VkVertexInputBindingDescription2EXT b[]; } S_vkCmdSetVertexInputEXT;      /* (the attributes behind the bindings) */
DQ_BEGIN(vkCmdSetVertexInputEXT) r_vkCmdSetVertexInputEXT(p->c, p->nb, p->b, p->na, (const VkVertexInputAttributeDescription2EXT *)(p->b + p->nb)); }
static void VKAPI_PTR q_vkCmdSetVertexInputEXT(VkCommandBuffer c, uint32_t nb, const VkVertexInputBindingDescription2EXT *b, uint32_t na, const VkVertexInputAttributeDescription2EXT *a) {
    if (g_dq_direct) { r_vkCmdSetVertexInputEXT(c, nb, b, na, a); return; }
    S_vkCmdSetVertexInputEXT *p = dq_put(x_vkCmdSetVertexInputEXT, sizeof *p + nb * sizeof *b + na * sizeof *a);
    p->c = c; p->nb = nb; p->na = na; if (nb) memcpy(p->b, b, nb * sizeof *b); if (na) memcpy(p->b + nb, a, na * sizeof *a); dq_done();
}

/* Descriptor writes: what differs between them, and their infos; the structures are built again on the other side. */
typedef struct { VkDescriptorSet set; uint32_t binding, elem, count, type; } DqWrite;      /* then count infos (24 bytes each, buffer or image) */
static int dq_is_image(VkDescriptorType t) { return t == VK_DESCRIPTOR_TYPE_SAMPLER || t == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER || t == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE || t == VK_DESCRIPTOR_TYPE_STORAGE_IMAGE || t == VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT; }
typedef char dq_info_sizes[sizeof(VkDescriptorImageInfo) == 24 && sizeof(VkDescriptorBufferInfo) == 24 && sizeof(DqWrite) == 24 ? 1 : -1];
static size_t dq_writes_size(uint32_t n, const VkWriteDescriptorSet *w) { size_t z = 0; for (uint32_t i = 0; i < n; i++) z += sizeof(DqWrite) + (size_t)w[i].descriptorCount * 24; return z; }
static void dq_writes_put(uint8_t *to, uint32_t n, const VkWriteDescriptorSet *w) {
    for (uint32_t i = 0; i < n; i++) {
        DqWrite *d = (DqWrite *)to;
        d->set = w[i].dstSet; d->binding = w[i].dstBinding; d->elem = w[i].dstArrayElement; d->count = w[i].descriptorCount; d->type = (uint32_t)w[i].descriptorType;
        memcpy(d + 1, dq_is_image(w[i].descriptorType) ? (const void *)w[i].pImageInfo : (const void *)w[i].pBufferInfo, (size_t)w[i].descriptorCount * 24);
        to += sizeof *d + (size_t)w[i].descriptorCount * 24;
    }
}
static const VkWriteDescriptorSet *dq_writes_get(const uint8_t *at, uint32_t n) {      /* driver thread */
    static VkWriteDescriptorSet *w; static uint32_t cap;
    if (cap < n) { w = realloc(w, (cap = n + 64) * sizeof *w); memset(w, 0, cap * sizeof *w); for (uint32_t i = 0; i < cap; i++) w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; }
    for (uint32_t i = 0; i < n; i++) {
        const DqWrite *d = (const DqWrite *)at;
        const int im = dq_is_image((VkDescriptorType)d->type);
        w[i].dstSet = d->set; w[i].dstBinding = d->binding; w[i].dstArrayElement = d->elem; w[i].descriptorCount = d->count; w[i].descriptorType = (VkDescriptorType)d->type;
        w[i].pImageInfo = im ? (const VkDescriptorImageInfo *)(d + 1) : NULL; w[i].pBufferInfo = im ? NULL : (const VkDescriptorBufferInfo *)(d + 1);
        at += sizeof *d + (size_t)d->count * 24;
    }
    return w;
}
typedef struct { uint64_t n; uint8_t a[]; } S_vkUpdateDescriptorSets;
DQ_BEGIN(vkUpdateDescriptorSets) r_vkUpdateDescriptorSets(V.device, (uint32_t)p->n, dq_writes_get(p->a, (uint32_t)p->n), 0, NULL); }
static void VKAPI_PTR q_vkUpdateDescriptorSets(VkDevice dev, uint32_t n, const VkWriteDescriptorSet *w, uint32_t nc, const VkCopyDescriptorSet *cs) {
    if (g_dq_direct || nc) { dq_drain(); r_vkUpdateDescriptorSets(dev, n, w, nc, cs); return; }
    S_vkUpdateDescriptorSets *p = dq_put(x_vkUpdateDescriptorSets, sizeof *p + dq_writes_size(n, w)); p->n = n; dq_writes_put(p->a, n, w); dq_done();
}
typedef struct { VkCommandBuffer c; VkPipelineLayout l; VkPipelineBindPoint b; uint32_t set; uint64_t n; uint8_t a[]; } S_vkCmdPushDescriptorSetKHR;
DQ_BEGIN(vkCmdPushDescriptorSetKHR) r_vkCmdPushDescriptorSetKHR(p->c, p->b, p->l, p->set, (uint32_t)p->n, dq_writes_get(p->a, (uint32_t)p->n)); }
static void VKAPI_PTR q_vkCmdPushDescriptorSetKHR(VkCommandBuffer c, VkPipelineBindPoint b, VkPipelineLayout l, uint32_t set, uint32_t n, const VkWriteDescriptorSet *w) {
    if (g_dq_direct) { r_vkCmdPushDescriptorSetKHR(c, b, l, set, n, w); return; }
    S_vkCmdPushDescriptorSetKHR *p = dq_put(x_vkCmdPushDescriptorSetKHR, sizeof *p + dq_writes_size(n, w)); p->c = c; p->l = l; p->b = b; p->set = set; p->n = n; dq_writes_put(p->a, n, w); dq_done();
}

typedef struct { VkCommandBuffer c; VkRenderingInfo ri; int depth, stencil; VkRenderingAttachmentInfo a[]; } S_vkCmdBeginRendering;      /* colours, depth, stencil */
DQ_BEGIN(vkCmdBeginRendering)
    VkRenderingInfo ri = p->ri;
    ri.pColorAttachments = ri.colorAttachmentCount ? p->a : NULL;
    ri.pDepthAttachment = p->depth ? p->a + ri.colorAttachmentCount : NULL;
    ri.pStencilAttachment = p->stencil ? p->a + ri.colorAttachmentCount + (p->depth != 0) : NULL;
    r_vkCmdBeginRendering(p->c, &ri);
}
static void VKAPI_PTR q_vkCmdBeginRendering(VkCommandBuffer c, const VkRenderingInfo *ri) {
    if (g_dq_direct || ri->pNext) { dq_drain(); r_vkCmdBeginRendering(c, ri); return; }
    const uint32_t n = ri->colorAttachmentCount;
    S_vkCmdBeginRendering *p = dq_put(x_vkCmdBeginRendering, sizeof *p + (n + 2) * sizeof p->a[0]);
    p->c = c; p->ri = *ri; p->depth = ri->pDepthAttachment != NULL; p->stencil = ri->pStencilAttachment != NULL;
    if (n) memcpy(p->a, ri->pColorAttachments, n * sizeof p->a[0]);
    if (p->depth) p->a[n] = *ri->pDepthAttachment;
    if (p->stencil) p->a[n + (p->depth != 0)] = *ri->pStencilAttachment;
    dq_done();
}
typedef struct { VkCommandBuffer c; VkPipelineStageFlags s, d; VkDependencyFlags f; uint32_t nm, nb, ni; uint64_t a[]; } S_vkCmdPipelineBarrier;      /* memory (24 bytes), buffer, image barriers */
static void (VKAPI_PTR *r_vkCmdPipelineBarrier)(VkCommandBuffer, VkFlags, VkFlags, VkFlags, uint32_t, const void *, uint32_t, const void *, uint32_t, const VkImageMemoryBarrier *);      /* (nvn_vk.c's own type) */
static void x_vkCmdPipelineBarrier(const void *v_) {
    const S_vkCmdPipelineBarrier *p = v_;
    const uint8_t *m = (const uint8_t *)p->a, *b = m + p->nm * sizeof(VkMemoryBarrier), *i = b + p->nb * sizeof(VkBufferMemoryBarrier);
    r_vkCmdPipelineBarrier(p->c, p->s, p->d, p->f, p->nm, p->nm ? m : NULL, p->nb, p->nb ? b : NULL, p->ni, p->ni ? (const VkImageMemoryBarrier *)i : NULL);
}
static void VKAPI_PTR q_vkCmdPipelineBarrier(VkCommandBuffer c, VkFlags s, VkFlags d, VkFlags f, uint32_t nm, const void *m, uint32_t nb, const void *b, uint32_t ni, const VkImageMemoryBarrier *i) {
    if (g_dq_direct) { r_vkCmdPipelineBarrier(c, s, d, f, nm, m, nb, b, ni, i); return; }
    const size_t zm = nm * sizeof(VkMemoryBarrier), zb = nb * sizeof(VkBufferMemoryBarrier), zi = ni * sizeof(VkImageMemoryBarrier);
    S_vkCmdPipelineBarrier *p = dq_put(x_vkCmdPipelineBarrier, sizeof *p + zm + zb + zi);
    p->c = c; p->s = s; p->d = d; p->f = f; p->nm = nm; p->nb = nb; p->ni = ni;
    uint8_t *to = (uint8_t *)p->a;
    if (zm) memcpy(to, m, zm); if (zb) memcpy(to + zm, b, zb); if (zi) memcpy(to + zm + zb, i, zi);
    dq_done();
}

/* Copies, blits and clears: two objects, two layouts, an array of regions. */
#define DQ_COPY(name, A, B, R_) typedef struct { VkCommandBuffer c; A a; B b; VkImageLayout la, lb; uint32_t n, flt; R_ r[]; } S_##name;
DQ_COPY(vkCmdCopyBuffer, VkBuffer, VkBuffer, VkBufferCopy)
DQ_BEGIN(vkCmdCopyBuffer) r_vkCmdCopyBuffer(p->c, p->a, p->b, p->n, p->r); }
static void VKAPI_PTR q_vkCmdCopyBuffer(VkCommandBuffer c, VkBuffer a, VkBuffer b, uint32_t n, const VkBufferCopy *r) {
    if (g_dq_direct) { r_vkCmdCopyBuffer(c, a, b, n, r); return; }
    S_vkCmdCopyBuffer *p = dq_put(x_vkCmdCopyBuffer, sizeof *p + n * sizeof *r); p->c = c; p->a = a; p->b = b; p->n = n; memcpy(p->r, r, n * sizeof *r); dq_done();
}
DQ_COPY(vkCmdCopyImage, VkImage, VkImage, VkImageCopy)
static void (VKAPI_PTR *r_vkCmdCopyImage)(VkCommandBuffer, VkImage, VkImageLayout, VkImage, VkImageLayout, uint32_t, const VkImageCopy *);
static void x_vkCmdCopyImage(const void *v_) { const S_vkCmdCopyImage *p = v_; r_vkCmdCopyImage(p->c, p->a, p->la, p->b, p->lb, p->n, p->r); }
static void VKAPI_PTR q_vkCmdCopyImage(VkCommandBuffer c, VkImage a, VkImageLayout la, VkImage b, VkImageLayout lb, uint32_t n, const VkImageCopy *r) {
    if (g_dq_direct) { r_vkCmdCopyImage(c, a, la, b, lb, n, r); return; }
    S_vkCmdCopyImage *p = dq_put(x_vkCmdCopyImage, sizeof *p + n * sizeof *r); p->c = c; p->a = a; p->la = la; p->b = b; p->lb = lb; p->n = n; memcpy(p->r, r, n * sizeof *r); dq_done();
}
DQ_COPY(vkCmdCopyBufferToImage, VkBuffer, VkImage, VkBufferImageCopy)
DQ_BEGIN(vkCmdCopyBufferToImage) r_vkCmdCopyBufferToImage(p->c, p->a, p->b, p->lb, p->n, p->r); }
static void VKAPI_PTR q_vkCmdCopyBufferToImage(VkCommandBuffer c, VkBuffer a, VkImage b, VkImageLayout lb, uint32_t n, const VkBufferImageCopy *r) {
    if (g_dq_direct) { r_vkCmdCopyBufferToImage(c, a, b, lb, n, r); return; }
    S_vkCmdCopyBufferToImage *p = dq_put(x_vkCmdCopyBufferToImage, sizeof *p + n * sizeof *r); p->c = c; p->a = a; p->b = b; p->lb = lb; p->n = n; memcpy(p->r, r, n * sizeof *r); dq_done();
}
DQ_COPY(vkCmdCopyImageToBuffer, VkImage, VkBuffer, VkBufferImageCopy)
DQ_BEGIN(vkCmdCopyImageToBuffer) r_vkCmdCopyImageToBuffer(p->c, p->a, p->la, p->b, p->n, p->r); }
static void VKAPI_PTR q_vkCmdCopyImageToBuffer(VkCommandBuffer c, VkImage a, VkImageLayout la, VkBuffer b, uint32_t n, const VkBufferImageCopy *r) {
    if (g_dq_direct) { r_vkCmdCopyImageToBuffer(c, a, la, b, n, r); return; }
    S_vkCmdCopyImageToBuffer *p = dq_put(x_vkCmdCopyImageToBuffer, sizeof *p + n * sizeof *r); p->c = c; p->a = a; p->la = la; p->b = b; p->n = n; memcpy(p->r, r, n * sizeof *r); dq_done();
}
DQ_COPY(vkCmdBlitImage, VkImage, VkImage, VkImageBlit)
DQ_BEGIN(vkCmdBlitImage) r_vkCmdBlitImage(p->c, p->a, p->la, p->b, p->lb, p->n, p->r, (VkFilter)p->flt); }
static void VKAPI_PTR q_vkCmdBlitImage(VkCommandBuffer c, VkImage a, VkImageLayout la, VkImage b, VkImageLayout lb, uint32_t n, const VkImageBlit *r, VkFilter flt) {
    if (g_dq_direct) { r_vkCmdBlitImage(c, a, la, b, lb, n, r, flt); return; }
    S_vkCmdBlitImage *p = dq_put(x_vkCmdBlitImage, sizeof *p + n * sizeof *r); p->c = c; p->a = a; p->la = la; p->b = b; p->lb = lb; p->n = n; p->flt = (uint32_t)flt; memcpy(p->r, r, n * sizeof *r); dq_done();
}
DQ_COPY(vkCmdResolveImage, VkImage, VkImage, VkImageResolve)
DQ_BEGIN(vkCmdResolveImage) r_vkCmdResolveImage(p->c, p->a, p->la, p->b, p->lb, p->n, p->r); }
static void VKAPI_PTR q_vkCmdResolveImage(VkCommandBuffer c, VkImage a, VkImageLayout la, VkImage b, VkImageLayout lb, uint32_t n, const VkImageResolve *r) {
    if (g_dq_direct) { r_vkCmdResolveImage(c, a, la, b, lb, n, r); return; }
    S_vkCmdResolveImage *p = dq_put(x_vkCmdResolveImage, sizeof *p + n * sizeof *r); p->c = c; p->a = a; p->la = la; p->b = b; p->lb = lb; p->n = n; memcpy(p->r, r, n * sizeof *r); dq_done();
}
typedef struct { VkCommandBuffer c; VkImage a; VkImageLayout la; uint32_t n; VkClearValue v; VkImageSubresourceRange r[]; } DqClear;
static void (VKAPI_PTR *r_vkCmdClearColorImage)(VkCommandBuffer, VkImage, VkImageLayout, const VkClearColorValue *, uint32_t, const VkImageSubresourceRange *);
static void x_vkCmdClearColorImage(const void *v_) { const DqClear *p = v_; r_vkCmdClearColorImage(p->c, p->a, p->la, &p->v.color, p->n, p->r); }
static void VKAPI_PTR q_vkCmdClearColorImage(VkCommandBuffer c, VkImage a, VkImageLayout la, const VkClearColorValue *v, uint32_t n, const VkImageSubresourceRange *r) {
    if (g_dq_direct) { r_vkCmdClearColorImage(c, a, la, v, n, r); return; }
    DqClear *p = dq_put(x_vkCmdClearColorImage, sizeof *p + n * sizeof *r); p->c = c; p->a = a; p->la = la; p->v.color = *v; p->n = n; memcpy(p->r, r, n * sizeof *r); dq_done();
}
static PFN_vkCmdClearDepthStencilImage r_vkCmdClearDepthStencilImage;
static void x_vkCmdClearDepthStencilImage(const void *v_) { const DqClear *p = v_; r_vkCmdClearDepthStencilImage(p->c, p->a, p->la, &p->v.depthStencil, p->n, p->r); }
static void VKAPI_PTR q_vkCmdClearDepthStencilImage(VkCommandBuffer c, VkImage a, VkImageLayout la, const VkClearDepthStencilValue *v, uint32_t n, const VkImageSubresourceRange *r) {
    if (g_dq_direct) { r_vkCmdClearDepthStencilImage(c, a, la, v, n, r); return; }
    DqClear *p = dq_put(x_vkCmdClearDepthStencilImage, sizeof *p + n * sizeof *r); p->c = c; p->a = a; p->la = la; p->v.depthStencil = *v; p->n = n; memcpy(p->r, r, n * sizeof *r); dq_done();
}
typedef struct { VkCommandBuffer c; uint32_t na, nr; VkClearAttachment a[]; } S_vkCmdClearAttachments;      /* (the rectangles behind) */
DQ_BEGIN(vkCmdClearAttachments) r_vkCmdClearAttachments(p->c, p->na, p->a, p->nr, (const VkClearRect *)(p->a + p->na)); }
static void VKAPI_PTR q_vkCmdClearAttachments(VkCommandBuffer c, uint32_t na, const VkClearAttachment *a, uint32_t nr, const VkClearRect *r) {
    if (g_dq_direct) { r_vkCmdClearAttachments(c, na, a, nr, r); return; }
    S_vkCmdClearAttachments *p = dq_put(x_vkCmdClearAttachments, sizeof *p + na * sizeof *a + nr * sizeof *r); p->c = c; p->na = na; p->nr = nr; memcpy(p->a, a, na * sizeof *a); memcpy(p->a + na, r, nr * sizeof *r); dq_done();
}

/* Command buffers and submissions. Their results are looked at where they are known; a failure ends the game as before. */
static VkResult (VKAPI_PTR *r_vkBeginCommandBuffer)(VkCommandBuffer, const VkCommandBufferBeginInfo *);
static VkResult (VKAPI_PTR *r_vkEndCommandBuffer)(VkCommandBuffer);
static VkResult (VKAPI_PTR *r_vkResetCommandBuffer)(VkCommandBuffer, VkFlags);
static VkResult (VKAPI_PTR *r_vkQueueSubmit)(VkQueue, uint32_t, const VkSubmitInfo *, VkFence);
typedef struct { VkCommandBuffer c; VkFlags f; } DqCmd;
static void x_vkBeginCommandBuffer(const void *v_) { const DqCmd *p = v_; VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; bi.flags = p->f; VKC(r_vkBeginCommandBuffer(p->c, &bi)); }
static void x_vkEndCommandBuffer(const void *v_) { const DqCmd *p = v_; VKC(r_vkEndCommandBuffer(p->c)); }
static void x_vkResetCommandBuffer(const void *v_) { const DqCmd *p = v_; VKC(r_vkResetCommandBuffer(p->c, p->f)); }
static VkResult VKAPI_PTR q_vkBeginCommandBuffer(VkCommandBuffer c, const VkCommandBufferBeginInfo *bi) { if (g_dq_direct) return r_vkBeginCommandBuffer(c, bi); DqCmd *p = dq_put(x_vkBeginCommandBuffer, sizeof *p); p->c = c; p->f = bi->flags; dq_done(); return VK_SUCCESS; }
static VkResult VKAPI_PTR q_vkEndCommandBuffer(VkCommandBuffer c) { if (g_dq_direct) return r_vkEndCommandBuffer(c); DqCmd *p = dq_put(x_vkEndCommandBuffer, sizeof *p); p->c = c; dq_done(); return VK_SUCCESS; }
static VkResult VKAPI_PTR q_vkResetCommandBuffer(VkCommandBuffer c, VkFlags f) { if (g_dq_direct) return r_vkResetCommandBuffer(c, f); DqCmd *p = dq_put(x_vkResetCommandBuffer, sizeof *p); p->c = c; p->f = f; dq_done(); return VK_SUCCESS; }
typedef struct { VkQueue q; VkFence f; VkCommandBuffer c; VkSemaphore w, s; VkPipelineStageFlags st; } S_vkQueueSubmit;
static void x_vkQueueSubmit(const void *v_) {
    const S_vkQueueSubmit *p = v_;
    VkSubmitInfo sb = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    if (p->w) { sb.waitSemaphoreCount = 1; sb.pWaitSemaphores = &p->w; sb.pWaitDstStageMask = &p->st; }
    if (p->s) { sb.signalSemaphoreCount = 1; sb.pSignalSemaphores = &p->s; }
    if (p->c) { sb.commandBufferCount = 1; sb.pCommandBuffers = &p->c; }
    VKC(r_vkQueueSubmit(p->q, 1, &sb, p->f));
}
static VkResult VKAPI_PTR q_vkQueueSubmit(VkQueue q, uint32_t n, const VkSubmitInfo *s, VkFence f) {
    if (g_dq_direct || n != 1 || s->pNext || s->waitSemaphoreCount > 1 || s->signalSemaphoreCount > 1 || s->commandBufferCount > 1) { dq_drain(); return r_vkQueueSubmit(q, n, s, f); }
    S_vkQueueSubmit *p = dq_put(x_vkQueueSubmit, sizeof *p);
    p->q = q; p->f = f; p->c = s->commandBufferCount ? s->pCommandBuffers[0] : NULL; p->w = s->waitSemaphoreCount ? s->pWaitSemaphores[0] : NULL;
    p->st = s->waitSemaphoreCount ? s->pWaitDstStageMask[0] : 0; p->s = s->signalSemaphoreCount ? s->pSignalSemaphores[0] : NULL;
    dq_done(); dq_publish();                       /* the GPU is to start on it now */
    return VK_SUCCESS;
}

/* Calls that wait for the ring first (see the top), or only publish it. */
static VkResult (VKAPI_PTR *r_vkQueuePresentKHR)(VkQueue, const VkPresentInfoKHR *);
static VkResult (VKAPI_PTR *r_vkDeviceWaitIdle)(VkDevice);
static VkResult (VKAPI_PTR *r_vkAllocateCommandBuffers)(VkDevice, const VkCommandBufferAllocateInfo *, VkCommandBuffer *);
static void (VKAPI_PTR *r_vkDestroyCommandPool)(VkDevice, VkCommandPool, const VkAllocationCallbacks *);
static void (VKAPI_PTR *r_vkDestroyDevice)(VkDevice, const VkAllocationCallbacks *);
static VkResult (VKAPI_PTR *r_vkWaitForFences)(VkDevice, uint32_t, const VkFence *, VkBool32, uint64_t);
static PFN_vkGetFenceStatus r_vkGetFenceStatus;
static VkResult VKAPI_PTR q_vkQueuePresentKHR(VkQueue q, const VkPresentInfoKHR *p) { dq_drain(); return r_vkQueuePresentKHR(q, p); }
static VkResult VKAPI_PTR q_vkDeviceWaitIdle(VkDevice d) { dq_drain(); return r_vkDeviceWaitIdle(d); }
static VkResult VKAPI_PTR q_vkAllocateCommandBuffers(VkDevice d, const VkCommandBufferAllocateInfo *i, VkCommandBuffer *c) { dq_drain(); return r_vkAllocateCommandBuffers(d, i, c); }
static void VKAPI_PTR q_vkDestroyCommandPool(VkDevice d, VkCommandPool p, const VkAllocationCallbacks *a) { dq_drain(); r_vkDestroyCommandPool(d, p, a); }
static void VKAPI_PTR q_vkDestroyDevice(VkDevice d, const VkAllocationCallbacks *a) { dq_drain(); r_vkDestroyDevice(d, a); }
static VkResult VKAPI_PTR q_vkWaitForFences(VkDevice d, uint32_t n, const VkFence *f, VkBool32 all, uint64_t t) { dq_push(); return r_vkWaitForFences(d, n, f, all, t); }
static VkResult VKAPI_PTR q_vkGetFenceStatus(VkDevice d, VkFence f) { dq_push(); return r_vkGetFenceStatus(d, f); }

static void dq_init(void) {                        /* vkd_init, when every function pointer is there; render thread */
    const char *e = getenv("SSBU_VK_DRVTHREAD");
    SYSTEM_INFO si;
    GetSystemInfo(&si);
#ifdef _WIN32
    g_dq_mode = e ? atoi(e) : si.dwNumberOfProcessors >= 6;
#else
    g_dq_mode = e ? atoi(e) : 0;
#endif
    if (!g_dq_mode) { printf("nvn_vk: driver calls on the render thread (SSBU_VK_DRVTHREAD)\n"); return; }
    g_dq = _aligned_malloc(DQ_SIZE, 64);
    g_dq_ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!g_dq || !g_dq_ev) return;
#define T(n) r_##n = n; if (n) n = q_##n;
    T(vkCmdEndRendering) T(vkCmdBindPipeline) T(vkCmdSetViewport) T(vkCmdSetScissor) T(vkCmdSetDepthBias) T(vkCmdSetStencilCompareMask) T(vkCmdSetStencilWriteMask) T(vkCmdSetStencilReference)
    T(vkCmdSetLineWidth) T(vkCmdSetCullMode) T(vkCmdSetFrontFace) T(vkCmdSetPrimitiveTopology) T(vkCmdSetDepthTestEnable) T(vkCmdSetDepthWriteEnable) T(vkCmdSetDepthCompareOp) T(vkCmdSetStencilTestEnable)
    T(vkCmdSetStencilOp) T(vkCmdSetDepthBiasEnable) T(vkCmdSetPrimitiveRestartEnable) T(vkCmdSetRasterizerDiscardEnable) T(vkCmdBindIndexBuffer) T(vkCmdDraw) T(vkCmdDrawIndexed) T(vkCmdDispatch)
    T(vkCmdResetQueryPool) T(vkCmdWriteTimestamp) T(vkCmdSetColorBlendEnableEXT) T(vkCmdSetColorBlendEquationEXT) T(vkCmdSetColorWriteMaskEXT) T(vkCmdSetPolygonModeEXT) T(vkCmdSetAlphaToCoverageEnableEXT)
    T(vkCmdSetDepthClampEnableEXT) T(vkCmdSetCheckpointNV) T(vkCmdSetBlendConstants) T(vkCmdSetSampleMaskEXT) T(vkCmdPushConstants) T(vkCmdBindDescriptorSets) T(vkCmdBindVertexBuffers) T(vkCmdBindVertexBuffers2)
    T(vkCmdSetVertexInputEXT) T(vkUpdateDescriptorSets) T(vkCmdPushDescriptorSetKHR) T(vkCmdBeginRendering) T(vkCmdPipelineBarrier) T(vkCmdCopyBuffer) T(vkCmdCopyImage) T(vkCmdCopyBufferToImage)
    T(vkCmdCopyImageToBuffer) T(vkCmdBlitImage) T(vkCmdResolveImage) T(vkCmdClearColorImage) T(vkCmdClearDepthStencilImage) T(vkCmdClearAttachments)
    T(vkBeginCommandBuffer) T(vkEndCommandBuffer) T(vkResetCommandBuffer) T(vkQueueSubmit)
    T(vkQueuePresentKHR) T(vkDeviceWaitIdle) T(vkAllocateCommandBuffers) T(vkDestroyCommandPool) T(vkDestroyDevice) T(vkWaitForFences) T(vkGetFenceStatus)
#undef T
    g_dq_tid = GetCurrentThreadId(); g_dq_on = 1; g_dq_direct = 0;
    CreateThread(NULL, 0, dq_thread, NULL, 0, NULL);
    printf("nvn_vk: driver calls on a thread of their own (SSBU_VK_DRVTHREAD=%d)\n", g_dq_mode);
}
static void dq_frame(long long frame) {            /* at a present, between two frames */
    if (g_dq_mode != 2) return;
    dq_drain();
    g_dq_direct = (int)(frame / 300 & 1);
}
