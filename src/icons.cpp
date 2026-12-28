// Item icons (see icons.h).

#include "icons.h"

#include "items.h"
#include "log.h"
#include "overlay.h"

#include "imgui_impl_vulkan.h"

#include <wincodec.h>

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace icons {
namespace {

constexpr uint32_t kSize = 64;                 // icon pixels (square)
constexpr size_t kBytes = kSize * kSize * 4;   // RGBA8
constexpr size_t kKeep = 256;                  // uploaded icons kept when not on screen
// Hard cap on live descriptor sets (ready + retired, still waiting to be freed). The ImGui pool
// holds kMaxTextures + 9; ImGui_ImplVulkan_AddTexture does not check vkAllocateDescriptorSets and
// writes into an invalid set when the pool is full (driver access violation, 2026-12-28 crash).
constexpr size_t kBudget = kMaxTextures - 16;
constexpr uint64_t kGraceFrames = 12;          // frames before an unused icon may be freed
constexpr int kUploadsPerFrame = 8;

enum class State { Queued, Decoded, Ready, Failed };

struct Entry {
    State state = State::Queued;
    std::vector<uint8_t> px;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDescriptorSet ds = VK_NULL_HANDLE;
    uint64_t lastUsed = 0;
};

struct Retired {
    VkImage image;
    VkDeviceMemory mem;
    VkImageView view;
    VkDescriptorSet ds;
    uint64_t frame;
};

DeviceData* g_d = nullptr;
VkQueue g_queue = VK_NULL_HANDLE;
VkCommandPool g_pool = VK_NULL_HANDLE;
VkCommandBuffer g_cmd = VK_NULL_HANDLE;
VkFence g_fence = VK_NULL_HANDLE;
VkSampler g_sampler = VK_NULL_HANDLE;
VkPhysicalDeviceMemoryProperties g_memProps{};
// Vulkan functions this module loads itself (the layer's DeviceData table has only what the
// overlay needs).
struct Fn {
    PFN_vkCreateImage CreateImage;
    PFN_vkDestroyImage DestroyImage;
    PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements;
    PFN_vkBindImageMemory BindImageMemory;
    PFN_vkCreateBuffer CreateBuffer;
    PFN_vkDestroyBuffer DestroyBuffer;
    PFN_vkGetBufferMemoryRequirements GetBufferMemoryRequirements;
    PFN_vkAllocateMemory AllocateMemory;
    PFN_vkFreeMemory FreeMemory;
    PFN_vkBindBufferMemory BindBufferMemory;
    PFN_vkMapMemory MapMemory;
    PFN_vkUnmapMemory UnmapMemory;
    PFN_vkCmdPipelineBarrier CmdPipelineBarrier;
    PFN_vkCmdCopyBufferToImage CmdCopyBufferToImage;
    PFN_vkCreateSampler CreateSampler;
    PFN_vkDestroySampler DestroySampler;
    PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties;
};
Fn g_fn{};
bool g_ready = false;

std::mutex g_mutex; // guards g_entries states/px and g_requests
std::condition_variable g_cv;
std::unordered_map<uint32_t, Entry> g_entries;
std::deque<uint32_t> g_requests; // newest first: the rows on screen now load first
std::vector<Retired> g_retired;
uint64_t g_frame = 0;
bool g_hdr = false;
bool g_workerStarted = false;

// --- decoding (worker thread) -----------------------------------------------------------------

bool decode(IWICImagingFactory* f, const std::wstring& path, std::vector<uint8_t>& out)
{
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* fr = nullptr;
    IWICBitmapScaler* sc = nullptr;
    IWICFormatConverter* cv = nullptr;
    bool ok = false;
    if (SUCCEEDED(f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &fr)) && SUCCEEDED(f->CreateBitmapScaler(&sc)) &&
        SUCCEEDED(sc->Initialize(fr, kSize, kSize, WICBitmapInterpolationModeFant)) &&
        SUCCEEDED(f->CreateFormatConverter(&cv)) &&
        SUCCEEDED(cv->Initialize(sc, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                 WICBitmapPaletteTypeCustom))) {
        out.resize(kBytes);
        ok = SUCCEEDED(cv->CopyPixels(nullptr, kSize * 4, UINT(kBytes), out.data()));
    }
    if (cv) cv->Release();
    if (sc) sc->Release();
    if (fr) fr->Release();
    if (dec) dec->Release();
    return ok;
}

void worker()
{
    bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    IWICImagingFactory* f = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) {
        LOG("icons: WIC not available, no icons");
        if (com)
            CoUninitialize();
        return;
    }
    for (;;) {
        uint32_t id = 0;
        {
            std::unique_lock<std::mutex> lk(g_mutex);
            g_cv.wait(lk, [] { return !g_requests.empty(); });
            id = g_requests.front();
            g_requests.pop_front();
        }
        std::vector<uint8_t> px;
        bool ok = !items::iconDir().empty() && decode(f, items::iconDir() + std::to_wstring(id) + L".png", px);
        std::lock_guard<std::mutex> lk(g_mutex);
        auto it = g_entries.find(id);
        if (it == g_entries.end() || it->second.state != State::Queued)
            continue;
        if (ok) {
            it->second.px = std::move(px);
            it->second.state = State::Decoded;
        } else {
            it->second.state = State::Failed;
        }
    }
}

// --- Vulkan (render thread) -------------------------------------------------------------------

uint32_t memType(uint32_t bits, VkMemoryPropertyFlags want)
{
    for (uint32_t i = 0; i < g_memProps.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (g_memProps.memoryTypes[i].propertyFlags & want) == want)
            return i;
    return UINT32_MAX;
}

void destroy(VkImage image, VkDeviceMemory mem, VkImageView view, VkDescriptorSet ds)
{
    if (ds)
        ImGui_ImplVulkan_RemoveTexture(ds);
    if (view)
        g_d->DestroyImageView(g_d->device, view, nullptr);
    if (image)
        g_fn.DestroyImage(g_d->device, image, nullptr);
    if (mem)
        g_fn.FreeMemory(g_d->device, mem, nullptr);
}

size_t liveTextures()
{
    size_t n = g_retired.size();
    for (auto& [id, e] : g_entries)
        n += e.state == State::Ready;
    return n;
}

void retire(Entry& e)
{
    g_retired.push_back({e.image, e.mem, e.view, e.ds, g_frame});
    e.image = VK_NULL_HANDLE;
    e.mem = VK_NULL_HANDLE;
    e.view = VK_NULL_HANDLE;
    e.ds = VK_NULL_HANDLE;
}

// Uploads up to kUploadsPerFrame decoded icons in one submit and waits for it (small copies).
void uploadBatch()
{
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> batch;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        size_t live = liveTextures();
        size_t room = live < kBudget ? kBudget - live : 0;
        size_t maxBatch = room < size_t(kUploadsPerFrame) ? room : size_t(kUploadsPerFrame);
        for (auto& [id, e] : g_entries) {
            if (batch.size() >= maxBatch)
                break;
            if (e.state != State::Decoded)
                continue;
            batch.emplace_back(id, std::move(e.px));
            e.px.clear();
        }
    }
    if (batch.empty())
        return;

    VkDevice dev = g_d->device;
    // staging buffer for the whole batch
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = kBytes * batch.size();
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory stagingMem = VK_NULL_HANDLE;
    VkMemoryRequirements mr{};
    if (g_fn.CreateBuffer(dev, &bci, nullptr, &staging) != VK_SUCCESS)
        return;
    g_fn.GetBufferMemoryRequirements(dev, staging, &mr);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = memType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    void* map = nullptr;
    if (mai.memoryTypeIndex == UINT32_MAX || g_fn.AllocateMemory(dev, &mai, nullptr, &stagingMem) != VK_SUCCESS ||
        g_fn.BindBufferMemory(dev, staging, stagingMem, 0) != VK_SUCCESS ||
        g_fn.MapMemory(dev, stagingMem, 0, VK_WHOLE_SIZE, 0, &map) != VK_SUCCESS) {
        if (stagingMem)
            g_fn.FreeMemory(dev, stagingMem, nullptr);
        g_fn.DestroyBuffer(dev, staging, nullptr);
        return;
    }
    for (size_t i = 0; i < batch.size(); ++i) {
        auto* dst = static_cast<uint8_t*>(map) + i * kBytes;
        if (g_hdr) { // same PQ encoding the overlay gives the menu's vertex colours
            const auto* src = reinterpret_cast<const uint32_t*>(batch[i].second.data());
            auto* d32 = reinterpret_cast<uint32_t*>(dst);
            for (size_t p = 0; p < kSize * kSize; ++p)
                d32[p] = overlay::encodeHdr10Pixel(src[p]);
        } else {
            memcpy(dst, batch[i].second.data(), kBytes);
        }
    }
    g_fn.UnmapMemory(dev, stagingMem);

    struct Made {
        uint32_t id;
        VkImage image;
        VkDeviceMemory mem;
    };
    std::vector<Made> made;
    for (auto& [id, px] : batch) {
        VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ici.imageType = VK_IMAGE_TYPE_2D;
        ici.format = VK_FORMAT_R8G8B8A8_UNORM;
        ici.extent = {kSize, kSize, 1};
        ici.mipLevels = 1;
        ici.arrayLayers = 1;
        ici.samples = VK_SAMPLE_COUNT_1_BIT;
        ici.tiling = VK_IMAGE_TILING_OPTIMAL;
        ici.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImage img = VK_NULL_HANDLE;
        VkDeviceMemory mem = VK_NULL_HANDLE;
        if (g_fn.CreateImage(dev, &ici, nullptr, &img) != VK_SUCCESS)
            break;
        VkMemoryRequirements imr{};
        g_fn.GetImageMemoryRequirements(dev, img, &imr);
        VkMemoryAllocateInfo iai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        iai.allocationSize = imr.size;
        iai.memoryTypeIndex = memType(imr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (iai.memoryTypeIndex == UINT32_MAX || g_fn.AllocateMemory(dev, &iai, nullptr, &mem) != VK_SUCCESS ||
            g_fn.BindImageMemory(dev, img, mem, 0) != VK_SUCCESS) {
            if (mem)
                g_fn.FreeMemory(dev, mem, nullptr);
            g_fn.DestroyImage(dev, img, nullptr);
            break;
        }
        made.push_back({id, img, mem});
    }

    if (!made.empty()) {
        g_d->ResetCommandPool(dev, g_pool, 0);
        VkCommandBufferBeginInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        g_d->BeginCommandBuffer(g_cmd, &cbi);
        for (size_t i = 0; i < made.size(); ++i) {
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = made[i].image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            g_fn.CmdPipelineBarrier(g_cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                                    nullptr, 1, &b);
            VkBufferImageCopy r{};
            r.bufferOffset = i * kBytes;
            r.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            r.imageExtent = {kSize, kSize, 1};
            g_fn.CmdCopyBufferToImage(g_cmd, staging, made[i].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
            b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            g_fn.CmdPipelineBarrier(g_cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                                    0, nullptr, 1, &b);
        }
        g_d->EndCommandBuffer(g_cmd);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &g_cmd;
        g_d->ResetFences(dev, 1, &g_fence);
        bool submitted = g_d->QueueSubmit(g_queue, 1, &si, g_fence) == VK_SUCCESS &&
                         g_d->WaitForFences(dev, 1, &g_fence, VK_TRUE, 2'000'000'000ull) == VK_SUCCESS;
        std::lock_guard<std::mutex> lk(g_mutex);
        for (const Made& m : made) {
            VkImageView view = VK_NULL_HANDLE;
            VkDescriptorSet ds = VK_NULL_HANDLE;
            if (submitted) {
                VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
                vci.image = m.image;
                vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
                vci.format = VK_FORMAT_R8G8B8A8_UNORM;
                vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                if (g_d->CreateImageView(dev, &vci, nullptr, &view) == VK_SUCCESS)
                    ds = ImGui_ImplVulkan_AddTexture(g_sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            }
            auto it = g_entries.find(m.id);
            if (!ds || it == g_entries.end()) {
                destroy(m.image, m.mem, view, ds);
                if (it != g_entries.end())
                    it->second.state = State::Failed;
                continue;
            }
            Entry& e = it->second;
            e.image = m.image;
            e.mem = m.mem;
            e.view = view;
            e.ds = ds;
            e.state = State::Ready;
            e.lastUsed = g_frame;
        }
    }
    g_fn.FreeMemory(dev, stagingMem, nullptr);
    g_fn.DestroyBuffer(dev, staging, nullptr);
    // icons that did not get an image this frame go back to Queued (decoded again later)
    std::lock_guard<std::mutex> lk(g_mutex);
    for (auto& [id, px] : batch) {
        auto it = g_entries.find(id);
        if (it != g_entries.end() && it->second.state == State::Decoded && it->second.px.empty()) {
            it->second.state = State::Queued;
            g_requests.push_back(id);
        }
    }
    g_cv.notify_one();
}

void evict()
{
    // free retired textures once no in-flight frame can still sample them
    for (size_t i = 0; i < g_retired.size();) {
        if (g_frame - g_retired[i].frame > kGraceFrames) {
            destroy(g_retired[i].image, g_retired[i].mem, g_retired[i].view, g_retired[i].ds);
            g_retired[i] = g_retired.back();
            g_retired.pop_back();
        } else {
            ++i;
        }
    }
    std::lock_guard<std::mutex> lk(g_mutex);
    size_t ready = 0;
    for (auto& [id, e] : g_entries)
        ready += e.state == State::Ready;
    if (ready <= kKeep)
        return;
    // Retiring is safe for anything not drawn in this frame: the GPU objects are only destroyed
    // kGraceFrames later (see g_retired above).
    std::vector<std::pair<uint64_t, uint32_t>> old;
    for (auto& [id, e] : g_entries)
        if (e.state == State::Ready && e.lastUsed < g_frame)
            old.emplace_back(e.lastUsed, id);
    std::sort(old.begin(), old.end());
    for (size_t i = 0; i < old.size() && ready > kKeep; ++i, --ready) {
        Entry& e = g_entries[old[i].second];
        retire(e);
        g_entries.erase(old[i].second);
    }
}

} // namespace

void setDevice(DeviceData* d, VkQueue queue, uint32_t family)
{
    if (g_ready)
        return;
    g_d = d;
    g_queue = queue;
    auto dev = [d](const char* n) { return d->GetDeviceProcAddr(d->device, n); };
#define ICONS_LOAD(name) g_fn.name = reinterpret_cast<PFN_vk##name>(dev("vk" #name))
    ICONS_LOAD(CreateImage);
    ICONS_LOAD(DestroyImage);
    ICONS_LOAD(GetImageMemoryRequirements);
    ICONS_LOAD(BindImageMemory);
    ICONS_LOAD(CreateBuffer);
    ICONS_LOAD(DestroyBuffer);
    ICONS_LOAD(GetBufferMemoryRequirements);
    ICONS_LOAD(AllocateMemory);
    ICONS_LOAD(FreeMemory);
    ICONS_LOAD(BindBufferMemory);
    ICONS_LOAD(MapMemory);
    ICONS_LOAD(UnmapMemory);
    ICONS_LOAD(CmdPipelineBarrier);
    ICONS_LOAD(CmdCopyBufferToImage);
    ICONS_LOAD(CreateSampler);
    ICONS_LOAD(DestroySampler);
#undef ICONS_LOAD
    g_fn.GetPhysicalDeviceMemoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
        d->instance->GetInstanceProcAddr(d->instance->instance, "vkGetPhysicalDeviceMemoryProperties"));
    const void* const* all = reinterpret_cast<const void* const*>(&g_fn);
    for (size_t i = 0; i < sizeof(Fn) / sizeof(void*); ++i)
        if (!all[i]) {
            LOG("icons: Vulkan function %zu missing, no icons", i);
            return;
        }
    g_fn.GetPhysicalDeviceMemoryProperties(d->physicalDevice, &g_memProps);

    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pci.queueFamilyIndex = family;
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.maxLod = 1.0f;
    if (d->CreateCommandPool(d->device, &pci, nullptr, &g_pool) != VK_SUCCESS)
        return;
    cai.commandPool = g_pool;
    if (layerAllocateCommandBuffers(d, &cai, &g_cmd) != VK_SUCCESS || d->CreateFence(d->device, &fci, nullptr, &g_fence) != VK_SUCCESS ||
        g_fn.CreateSampler(d->device, &sci, nullptr, &g_sampler) != VK_SUCCESS) {
        LOG("icons: setup failed, no icons");
        return;
    }
    g_ready = true;
    LOG("icons: ready");
}

void frame(bool hdr10)
{
    if (!g_ready)
        return;
    ++g_frame;
    if (hdr10 != g_hdr) { // colour encoding changed: drop what we have, it reloads
        g_hdr = hdr10;
        std::lock_guard<std::mutex> lk(g_mutex);
        for (auto& [id, e] : g_entries)
            if (e.state == State::Ready)
                retire(e);
        g_entries.clear();
        g_requests.clear();
    }
    evict(); // first: frees budget for this frame's uploads
    uploadBatch();
}

ImTextureID get(uint32_t id)
{
    if (!g_ready || items::iconDir().empty())
        return ImTextureID(0);
    std::lock_guard<std::mutex> lk(g_mutex);
    auto it = g_entries.find(id);
    if (it == g_entries.end()) {
        if (!g_workerStarted) {
            g_workerStarted = true;
            std::thread(worker).detach();
        }
        g_entries[id] = Entry{};
        g_requests.push_front(id);
        if (g_requests.size() > 256) // stop decoding what scrolled away long ago
            g_requests.resize(256);
        g_cv.notify_one();
        return ImTextureID(0);
    }
    Entry& e = it->second;
    if (e.state == State::Ready) {
        e.lastUsed = g_frame;
        return ImTextureID(e.ds);
    }
    return ImTextureID(0);
}

void shutdown()
{
    if (!g_ready)
        return;
    std::lock_guard<std::mutex> lk(g_mutex);
    for (auto& [id, e] : g_entries)
        destroy(e.image, e.mem, e.view, e.ds);
    for (const Retired& r : g_retired)
        destroy(r.image, r.mem, r.view, r.ds);
    g_entries.clear();
    g_retired.clear();
    g_requests.clear();
    if (g_sampler)
        g_fn.DestroySampler(g_d->device, g_sampler, nullptr);
    if (g_fence)
        g_d->DestroyFence(g_d->device, g_fence, nullptr);
    if (g_pool)
        g_d->DestroyCommandPool(g_d->device, g_pool, nullptr);
    g_sampler = VK_NULL_HANDLE;
    g_fence = VK_NULL_HANDLE;
    g_pool = VK_NULL_HANDLE;
    g_cmd = VK_NULL_HANDLE;
    g_ready = false;
}

} // namespace icons
