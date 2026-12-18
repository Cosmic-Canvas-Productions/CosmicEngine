// Isolate presentation from rendering. Upload a completed Cosmic frame once,
// then run the same device-local source through all three candidate paths.
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;

void check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
        throw std::runtime_error(std::string(operation) + " VkResult " + std::to_string(int(result)));
}
void windows(HRESULT result, const char* operation) {
    if (FAILED(result)) throw std::runtime_error(std::string(operation) + " HRESULT " + std::to_string(result));
}
constexpr auto format = VK_FORMAT_B8G8R8A8_UNORM;
struct Image {
    VkImage image{};
    VkDeviceMemory memory{};
};
struct Probe {
    VkInstance instance{};
    VkPhysicalDevice gpu{};
    VkDevice device{};
    uint32_t family{};
    VkQueue queue{};
    VkCommandPool pool{};
    VkCommandBuffer command{};
    VkFence fence{};
    VkBuffer stage{};
    VkDeviceMemory hostMemory{};
    void* mapped{};
    VkExtent2D extent{};
    Image source{}, shared{};
    VkSurfaceKHR surface{};
    VkSwapchainKHR swapchain{};
    VkSemaphore available{}, complete{};
    VkExtent2D windowSize{};
    std::vector<VkImage> backbuffers;
    ComPtr<ID3D11Device> d3d;
    ComPtr<ID3D11Texture2D> texture;
    HANDLE handle{};
    bool shareReady{};
    bool consumerOwns{};
    VkDeviceSize size() const { return VkDeviceSize(extent.width)*extent.height*4; }

    ~Probe() {
        if (device) {
            vkDeviceWaitIdle(device);
            vkDestroySemaphore(device,available,nullptr);
            vkDestroySemaphore(device,complete,nullptr);
            vkDestroySwapchainKHR(device,swapchain,nullptr);
            for (auto item : {shared,source}) {
                vkDestroyImage(device,item.image,nullptr);
                vkFreeMemory(device,item.memory,nullptr);
            }
            if (mapped) vkUnmapMemory(device,hostMemory);
            vkDestroyBuffer(device,stage,nullptr);
            vkFreeMemory(device,hostMemory,nullptr);
            vkDestroyFence(device,fence,nullptr);
            vkDestroyCommandPool(device,pool,nullptr);
            vkDestroyDevice(device,nullptr);
        }
        if (handle) CloseHandle(handle);
        if (surface) vkDestroySurfaceKHR(instance,surface,nullptr);
        if (instance) vkDestroyInstance(instance,nullptr);
    }
    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags flags) const {
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(gpu,&memory);
        for (uint32_t i=0; i<memory.memoryTypeCount; ++i)
            if ((bits&(1u<<i)) && (memory.memoryTypes[i].propertyFlags&flags)==flags) return i;
        throw std::runtime_error("No compatible memory type");
    }
    void begin() {
        check(vkResetCommandBuffer(command,0),"reset");
        VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        info.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(command,&info),"begin");
    }
    void submit(bool present=false, bool mutex=false) {
        check(vkEndCommandBuffer(command),"end");
        check(vkResetFences(device,1,&fence),"reset fence");
        VkPipelineStageFlags stageFlags=VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submitInfo.commandBufferCount=1;
        submitInfo.pCommandBuffers=&command;
        if (present) {
            submitInfo.waitSemaphoreCount=submitInfo.signalSemaphoreCount=1;
            submitInfo.pWaitSemaphores=&available;
            submitInfo.pWaitDstStageMask=&stageFlags;
            submitInfo.pSignalSemaphores=&complete;
        }
        const uint64_t acquire=0,release=1;
        const uint32_t timeout=2000;
        VkWin32KeyedMutexAcquireReleaseInfoKHR sync{VK_STRUCTURE_TYPE_WIN32_KEYED_MUTEX_ACQUIRE_RELEASE_INFO_KHR};
        if (mutex) {
            sync.acquireCount=sync.releaseCount=1;
            sync.pAcquireSyncs=sync.pReleaseSyncs=&shared.memory;
            sync.pAcquireKeys=&acquire;
            sync.pAcquireTimeouts=&timeout;
            sync.pReleaseKeys=&release;
            submitInfo.pNext=&sync;
        }
        check(vkQueueSubmit(queue,1,&submitInfo,fence),"submit");
        check(vkWaitForFences(device,1,&fence,VK_TRUE,5000000000ull),"wait");
    }
    void layout(VkImage image,VkImageLayout oldLayout,VkImageLayout next,VkAccessFlags from,VkAccessFlags to,
                uint32_t src=VK_QUEUE_FAMILY_IGNORED,uint32_t dst=VK_QUEUE_FAMILY_IGNORED) {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask=from;barrier.dstAccessMask=to;
        barrier.oldLayout=oldLayout;barrier.newLayout=next;
        barrier.srcQueueFamilyIndex=src;barrier.dstQueueFamilyIndex=dst;
        barrier.image=image;
        barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            0,0,nullptr,0,nullptr,1,&barrier);
    }
    void image(Image& target,bool external) {
        VkExternalMemoryImageCreateInfo externalInfo{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
        externalInfo.handleTypes=VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        if (external) info.pNext=&externalInfo;
        info.imageType=VK_IMAGE_TYPE_2D;info.format=format;
        info.extent={extent.width,extent.height,1};info.arrayLayers=info.mipLevels=1;
        info.samples=VK_SAMPLE_COUNT_1_BIT;info.tiling=VK_IMAGE_TILING_OPTIMAL;
        info.usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        if (external) info.usage|=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        check(vkCreateImage(device,&info,nullptr,&target.image),"create image");
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device,target.image,&req);
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize=req.size;
        VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        VkImportMemoryWin32HandleInfoKHR importInfo{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
        if (external) {
            auto properties=reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(
                vkGetDeviceProcAddr(device,"vkGetMemoryWin32HandlePropertiesKHR"));
            if (!properties) throw std::runtime_error("No Vulkan Win32 memory import");
            VkMemoryWin32HandlePropertiesKHR bits{VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
            check(properties(device,VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT,handle,&bits),"texture memory");
            req.memoryTypeBits&=bits.memoryTypeBits;
            importInfo.handleType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
            importInfo.handle=handle;
            dedicated.image=target.image;
            importInfo.pNext=&dedicated;
            alloc.pNext=&importInfo;
        }
        alloc.memoryTypeIndex=memoryType(req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        check(vkAllocateMemory(device,&alloc,nullptr,&target.memory),"allocate image");
        check(vkBindImageMemory(device,target.image,target.memory,0),"bind image");
    }
    VkBufferImageCopy region() const {
        VkBufferImageCopy copy{};
        copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        copy.imageExtent={extent.width,extent.height,1};
        return copy;
    }
    void setup(HWND window, uint32_t width, uint32_t height,const uint32_t* pixels) {
        if (!width || !height || width>4096 || height>4096 || !pixels || !window)
            throw std::invalid_argument("Invalid probe input");
        extent={width,height};
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName="Cosmic viewport transfer study";app.apiVersion=VK_API_VERSION_1_2;
        const char* extensions[]={VK_KHR_SURFACE_EXTENSION_NAME,VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ci.enabledExtensionCount=2;ci.ppEnabledExtensionNames=extensions;ci.pApplicationInfo=&app;
        check(vkCreateInstance(&ci,nullptr,&instance),"instance");
        VkWin32SurfaceCreateInfoKHR surfaceInfo{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
        surfaceInfo.hwnd=window;surfaceInfo.hinstance=GetModuleHandleW(nullptr);
        check(vkCreateWin32SurfaceKHR(instance,&surfaceInfo,nullptr,&surface),"child surface");
        uint32_t count=0;
        check(vkEnumeratePhysicalDevices(instance,&count,nullptr),"device count");
        std::vector<VkPhysicalDevice> devices(count);
        check(vkEnumeratePhysicalDevices(instance,&count,devices.data()),"devices");
        for (auto candidate:devices) {
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(candidate,&props);
            if (!gpu || props.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) gpu=candidate;
        }
        if (!gpu) throw std::runtime_error("No Vulkan device");
        vkGetPhysicalDeviceQueueFamilyProperties(gpu,&count,nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu,&count,families.data());
        for (family=0;family<count;++family) {
            VkBool32 supported=0;
            check(vkGetPhysicalDeviceSurfaceSupportKHR(gpu,family,surface,&supported),"child support");
            if (supported && (families[family].queueFlags&VK_QUEUE_GRAPHICS_BIT)) break;
        }
        if (family==count) throw std::runtime_error("No present queue");
        const float priority=1;
        VkDeviceQueueCreateInfo q{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        q.queueFamilyIndex=family;q.queueCount=1;q.pQueuePriorities=&priority;
        const char* deviceExtensions[]={VK_KHR_SWAPCHAIN_EXTENSION_NAME,VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME,
            VK_KHR_WIN32_KEYED_MUTEX_EXTENSION_NAME};
        VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        deviceInfo.queueCreateInfoCount=1; deviceInfo.pQueueCreateInfos=&q;
        deviceInfo.enabledExtensionCount=3; deviceInfo.ppEnabledExtensionNames=deviceExtensions;
        check(vkCreateDevice(gpu,&deviceInfo,nullptr,&device),"device");
        vkGetDeviceQueue(device,family,0,&queue);
        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;poolInfo.queueFamilyIndex=family;
        check(vkCreateCommandPool(device,&poolInfo,nullptr,&pool),"pool");
        VkCommandBufferAllocateInfo cb{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cb.commandPool=pool;cb.commandBufferCount=1;
        check(vkAllocateCommandBuffers(device,&cb,&command),"command buffer");
        VkFenceCreateInfo f{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(vkCreateFence(device,&f,nullptr,&fence),"fence");
        VkSemaphoreCreateInfo sm{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        check(vkCreateSemaphore(device,&sm,nullptr,&available),"available");
        check(vkCreateSemaphore(device,&sm,nullptr,&complete),"complete");
        VkBufferCreateInfo b{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        b.size=size(); b.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        check(vkCreateBuffer(device,&b,nullptr,&stage),"staging buffer");
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device,stage,&req);
        VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        alloc.allocationSize=req.size;
        alloc.memoryTypeIndex=memoryType(req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT|
            VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        check(vkAllocateMemory(device,&alloc,nullptr,&hostMemory),"allocate stage");
        check(vkBindBufferMemory(device,stage,hostMemory,0),"bind stage");
        check(vkMapMemory(device,hostMemory,0,size(),0,&mapped),"map stage");
        std::memcpy(mapped,pixels,size());
        image(source,false);
        begin();
        layout(source.image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,0,VK_ACCESS_TRANSFER_WRITE_BIT);
        auto copy=region();
        vkCmdCopyBufferToImage(command,stage,source.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
        layout(source.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
        submit();
        std::memset(mapped,0,size());
    }
    void resize() {
        VkSurfaceCapabilitiesKHR caps{};
        check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu,surface,&caps),"surface capabilities");
        if (!(caps.supportedUsageFlags&VK_IMAGE_USAGE_TRANSFER_DST_BIT)) throw std::runtime_error("No swapchain transfer");
        windowSize=caps.currentExtent;
        uint32_t n=0;
        check(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu,surface,&n,nullptr),"surface formats");
        std::vector<VkSurfaceFormatKHR> formats(n);
        check(vkGetPhysicalDeviceSurfaceFormatsKHR(gpu,surface,&n,formats.data()),"surface formats");
        auto match=std::ranges::find(formats,format,&VkSurfaceFormatKHR::format);
        if (match==formats.end()) throw std::runtime_error("No BGRA child surface");
        VkSwapchainCreateInfoKHR sc{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        sc.surface=surface; sc.minImageCount=caps.minImageCount;
        sc.imageFormat=format;sc.imageColorSpace=match->colorSpace;sc.imageExtent=windowSize;
        sc.imageArrayLayers=1;sc.imageUsage=VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        sc.preTransform=caps.currentTransform;sc.compositeAlpha=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        sc.presentMode=VK_PRESENT_MODE_FIFO_KHR;sc.clipped=VK_TRUE;sc.oldSwapchain=swapchain;
        VkSwapchainKHR next{};
        check(vkCreateSwapchainKHR(device,&sc,nullptr,&next),"child swapchain");
        vkDestroySwapchainKHR(device,swapchain,nullptr);
        swapchain=next;
        check(vkGetSwapchainImagesKHR(device,swapchain,&n,nullptr),"child buffers");
        backbuffers.resize(n);
        check(vkGetSwapchainImagesKHR(device,swapchain,&n,backbuffers.data()),"child images");
    }
    void child() {
        if (!swapchain) resize();
        uint32_t index=0;
        check(vkAcquireNextImageKHR(device,swapchain,2000000000ull,available,VK_NULL_HANDLE,&index),"acquire child");
        auto dest=backbuffers.at(index);
        begin();
        layout(dest,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,0,VK_ACCESS_TRANSFER_WRITE_BIT);
        VkImageBlit blit{};
        blit.srcSubresource=blit.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        blit.srcOffsets[1]={int(extent.width),int(extent.height),1};
        blit.dstOffsets[1]={int(windowSize.width),int(windowSize.height),1};
        vkCmdBlitImage(command,source.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,dest,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1,&blit,VK_FILTER_LINEAR);
        layout(dest,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,VK_ACCESS_TRANSFER_WRITE_BIT,0);
        submit(true);
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.waitSemaphoreCount=1;present.pWaitSemaphores=&complete;present.swapchainCount=1;
        present.pSwapchains=&swapchain;present.pImageIndices=&index;
        check(vkQueuePresentKHR(queue,&present),"present child");
        check(vkQueueWaitIdle(queue),"retire present");
    }
    void makeShared() {
        VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        properties.pNext=&id;
        vkGetPhysicalDeviceProperties2(gpu,&properties);
        if (!id.deviceLUIDValid) throw std::runtime_error("Adapter LUID unavailable");
        ComPtr<IDXGIFactory1> factory;
        windows(CreateDXGIFactory1(IID_PPV_ARGS(&factory)),"DXGI");
        ComPtr<IDXGIAdapter1> adapter;
        for (uint32_t i=0;;++i) {
            windows(factory->EnumAdapters1(i,adapter.ReleaseAndGetAddressOf()),"find matched adapter");
            DXGI_ADAPTER_DESC1 desc{};
            windows(adapter->GetDesc1(&desc),"adapter LUID");
            if (!std::memcmp(&desc.AdapterLuid,id.deviceLUID,sizeof(LUID))) break;
        }
        windows(D3D11CreateDevice(adapter.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr,0,D3D11_SDK_VERSION,&d3d,nullptr,nullptr),"D3D device");
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=extent.width;desc.Height=extent.height;desc.MipLevels=desc.ArraySize=1;
        desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;desc.SampleDesc.Count=1;
        desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        desc.MiscFlags=D3D11_RESOURCE_MISC_SHARED_NTHANDLE|D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        windows(d3d->CreateTexture2D(&desc,nullptr,&texture),"D3D texture");
        ComPtr<IDXGIResource1> resource;
        windows(texture.As(&resource),"resource");
        windows(resource->CreateSharedHandle(nullptr,DXGI_SHARED_RESOURCE_READ|DXGI_SHARED_RESOURCE_WRITE,nullptr,&handle),"share NT texture");
        image(shared,true);
        shareReady=true;
    }
    void share() {
        if (!shareReady) throw std::runtime_error("No shared texture");
        begin();
        layout(shared.image,consumerOwns ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,0,VK_ACCESS_TRANSFER_WRITE_BIT,VK_QUEUE_FAMILY_EXTERNAL,family);
        VkImageCopy copy{};
        copy.srcSubresource=copy.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        copy.extent={extent.width,extent.height,1};
        vkCmdCopyImage(command,source.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            shared.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
        layout(shared.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_GENERAL,
            VK_ACCESS_TRANSFER_WRITE_BIT,0,family,VK_QUEUE_FAMILY_EXTERNAL);
        submit(false,true);
        consumerOwns=true;
    }
    void read(uint32_t* dest) {
        begin();
        auto copy=region();
        vkCmdCopyImageToBuffer(command,source.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,stage,1,&copy);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&barrier,0,nullptr,0,nullptr);
        submit();
        std::memcpy(dest,mapped,size());
    }
};
thread_local std::string problem;
template<class F> const char* protect(F&& f) {
    try { f(); return nullptr; }
    catch (const std::exception& e) { problem=e.what();return problem.c_str(); }
}
} // namespace

extern "C" __declspec(dllexport) const char* startProbe(HWND window,uint32_t width,uint32_t height,
    const uint32_t* pixels, Probe** result) {
    return protect([&]{
        auto probe=std::make_unique<Probe>();
        probe->setup(window,width,height,pixels);
        *result=probe.release();
    });
}
extern "C" __declspec(dllexport) const char* transfer(Probe* probe,int path,uint32_t* pixels,HANDLE* handle) {
    return protect([&]{
        switch(path) {
            case 0: probe->read(pixels); break;
            case 1: probe->child(); break;
            case 2: probe->makeShared();*handle=probe->handle;break;
            case 3: probe->share();break;
            case 4: probe->resize();break;
            default: throw std::invalid_argument("Unknown transfer");
        }
    });
}
extern "C" __declspec(dllexport) void closeProbe(Probe* probe) { delete probe; }
