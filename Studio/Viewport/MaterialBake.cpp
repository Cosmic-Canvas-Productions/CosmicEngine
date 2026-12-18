#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

// The optional compiler check runs separately from every Scene/Game device.
// Inputs are resampled float4 texture planes. Output is a bounded set of three
// linear planes, read back for comparison with the portable authoring path.
namespace {
void check(VkResult result,const char* operation) {
    if (result!=VK_SUCCESS)
        throw std::runtime_error(std::string("Material ")+operation+" failed ("+std::to_string(int(result))+")");
}
struct Memory {
    VkBuffer buffer{};
    VkDeviceMemory allocation{};
    void* data{};
    VkDeviceSize size{};
};
struct Baker {
    VkInstance instance{};
    VkDebugUtilsMessengerEXT messenger{};
    PFN_vkDestroyDebugUtilsMessengerEXT remove{};
    std::atomic_uint errors{};
    VkPhysicalDevice gpu{};
    VkDevice device{};
    uint32_t family{};
    VkQueue queue{};
    VkCommandPool pool{};
    VkFence fence{};
    VkDescriptorSetLayout layout{};
    VkDescriptorPool descriptors{};
    VkPipelineLayout pipelineLayout{};
    VkPipeline pipeline{};
    VkShaderModule shader{};
    std::array<Memory,2> buffers{};
    ~Baker() {
        if (device) {
            vkDeviceWaitIdle(device);
            vkDestroyCommandPool(device,pool,nullptr);
            vkDestroyFence(device,fence,nullptr);
            vkDestroyPipeline(device,pipeline,nullptr);
            vkDestroyShaderModule(device,shader,nullptr);
            vkDestroyPipelineLayout(device,pipelineLayout,nullptr);
            vkDestroyDescriptorPool(device,descriptors,nullptr);
            vkDestroyDescriptorSetLayout(device,layout,nullptr);
            for (auto& m : buffers) {
                if (m.data) vkUnmapMemory(device,m.allocation);
                vkDestroyBuffer(device,m.buffer,nullptr);
                vkFreeMemory(device,m.allocation,nullptr);
            }
            vkDestroyDevice(device,nullptr);
        }
        if (messenger) remove(instance,messenger,nullptr);
        vkDestroyInstance(instance,nullptr);
    }
    static VKAPI_ATTR VkBool32 VKAPI_CALL report(VkDebugUtilsMessageSeverityFlagBitsEXT,
            VkDebugUtilsMessageTypeFlagsEXT,const VkDebugUtilsMessengerCallbackDataEXT* data,void* context) {
        ++static_cast<Baker*>(context)->errors;
        std::fprintf(stderr,"Material graph validation: %s\n",data->pMessage);
        return VK_FALSE;
    }
    void start(bool validate) {
        const char* layers[]={"VK_LAYER_KHRONOS_validation"};
        const char* extensions[]={VK_EXT_DEBUG_UTILS_EXTENSION_NAME};
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName="Cosmic Studio material check";
        app.apiVersion=VK_API_VERSION_1_2;
        VkInstanceCreateInfo create{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        create.pApplicationInfo=&app;
        if (validate) {
            create.enabledLayerCount=create.enabledExtensionCount=1;
            create.ppEnabledLayerNames=layers;
            create.ppEnabledExtensionNames=extensions;
        }
        check(vkCreateInstance(&create,nullptr,&instance),"instance");
        if (validate) {
            auto add=reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance,"vkCreateDebugUtilsMessengerEXT"));
            remove=reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
                vkGetInstanceProcAddr(instance,"vkDestroyDebugUtilsMessengerEXT"));
            if (!add || !remove) throw std::runtime_error("No Vulkan debug messenger");
            VkDebugUtilsMessengerCreateInfoEXT monitor{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
            monitor.pUserData=this;
            monitor.messageSeverity=VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
            monitor.messageType=VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT|VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
            monitor.pfnUserCallback=report;
            check(add(instance,&monitor,nullptr,&messenger),"validation");
        }
        uint32_t count{};
        check(vkEnumeratePhysicalDevices(instance,&count,nullptr),"device count");
        std::vector<VkPhysicalDevice> devices(count);
        check(vkEnumeratePhysicalDevices(instance,&count,devices.data()),"device list");
        for (auto physical : devices) {
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(physical,&props);
            if (props.apiVersion<VK_API_VERSION_1_2) continue;
            uint32_t n{};
            vkGetPhysicalDeviceQueueFamilyProperties(physical,&n,nullptr);
            std::vector<VkQueueFamilyProperties> options(n);
            vkGetPhysicalDeviceQueueFamilyProperties(physical,&n,options.data());
            for (uint32_t i=0;i<n;++i) {
                if (!(options[i].queueFlags&VK_QUEUE_COMPUTE_BIT)) continue;
                gpu=physical;
                family=i;
                break;
            }
            if (gpu && props.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) break;
        }
        if (!gpu) throw std::runtime_error("A Vulkan 1.2 compute device is required");
        float priority=.3f;
        VkDeviceQueueCreateInfo queues{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queues.queueCount=1;
        queues.pQueuePriorities=&priority;
        queues.queueFamilyIndex=family;
        VkDeviceCreateInfo logical{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        logical.pQueueCreateInfos=&queues;
        logical.queueCreateInfoCount=1;
        check(vkCreateDevice(gpu,&logical,nullptr,&device),"device");
        vkGetDeviceQueue(device,family,0,&queue);
    }
    void memory(Memory& item,VkDeviceSize bytes) {
        item.size=bytes;
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size=bytes;
        info.usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        check(vkCreateBuffer(device,&info,nullptr,&item.buffer),"storage buffer");
        VkMemoryRequirements need{};
        vkGetBufferMemoryRequirements(device,item.buffer,&need);
        VkPhysicalDeviceMemoryProperties types{};
        vkGetPhysicalDeviceMemoryProperties(gpu,&types);
        constexpr auto flags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (uint32_t i=0;i<types.memoryTypeCount;++i) {
            if (!(need.memoryTypeBits&(1u<<i)) || (types.memoryTypes[i].propertyFlags&flags)!=flags) continue;
            VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            alloc.allocationSize=need.size;
            alloc.memoryTypeIndex=i;
            check(vkAllocateMemory(device,&alloc,nullptr,&item.allocation),"memory");
            check(vkBindBufferMemory(device,item.buffer,item.allocation,0),"bind");
            check(vkMapMemory(device,item.allocation,0,bytes,0,&item.data),"map");
            return;
        }
        throw std::runtime_error("No coherent staging memory");
    }
    void bake(std::span<const uint32_t> code,uint32_t side,std::span<const float> inputs,std::span<float> output) {
        memory(buffers[0],inputs.size_bytes());
        memory(buffers[1],output.size_bytes());
        std::memcpy(buffers[0].data,inputs.data(),inputs.size_bytes());
        std::memset(buffers[1].data,0xff,output.size_bytes());
        VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        module.pCode=code.data();
        module.codeSize=code.size_bytes();
        check(vkCreateShaderModule(device,&module,nullptr,&shader),"shader");
        constexpr auto storage=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        constexpr auto compute=VK_SHADER_STAGE_COMPUTE_BIT;
        VkDescriptorSetLayoutBinding bindings[]={{0,storage,1,compute,nullptr},{1,storage,1,compute,nullptr}};
        VkDescriptorSetLayoutCreateInfo slots{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        slots.bindingCount=2;
        slots.pBindings=bindings;
        check(vkCreateDescriptorSetLayout(device,&slots,nullptr,&layout),"layout");
        VkPipelineLayoutCreateInfo pipeLayout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pipeLayout.setLayoutCount=1;
        pipeLayout.pSetLayouts=&layout;
        check(vkCreatePipelineLayout(device,&pipeLayout,nullptr,&pipelineLayout),"pipeline layout");
        VkComputePipelineCreateInfo build{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        build.layout=pipelineLayout;
        build.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        build.stage.module=shader;
        build.stage.stage=compute;
        build.stage.pName="main";
        check(vkCreateComputePipelines(device,VK_NULL_HANDLE,1,&build,nullptr,&pipeline),"compute pipeline");
        VkDescriptorPoolSize size{storage,2};
        VkDescriptorPoolCreateInfo arena{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        arena.maxSets=1;
        arena.poolSizeCount=1;
        arena.pPoolSizes=&size;
        check(vkCreateDescriptorPool(device,&arena,nullptr,&descriptors),"descriptor pool");
        VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool=descriptors;
        alloc.descriptorSetCount=1;
        alloc.pSetLayouts=&layout;
        VkDescriptorSet set{};
        check(vkAllocateDescriptorSets(device,&alloc,&set),"descriptor set");
        for (uint32_t i=0;i<buffers.size();++i) {
            auto& m=buffers[i];
            VkDescriptorBufferInfo range{m.buffer,0,m.size};
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet=set;
            write.dstBinding=i;
            write.descriptorCount=1;
            write.descriptorType=storage;
            write.pBufferInfo=&range;
            vkUpdateDescriptorSets(device,1,&write,0,nullptr);
        }
        VkCommandPoolCreateInfo setup{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        setup.queueFamilyIndex=family;
        check(vkCreateCommandPool(device,&setup,nullptr,&pool),"command pool");
        VkCommandBufferAllocateInfo request{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        request.commandPool=pool;
        request.commandBufferCount=1;
        VkCommandBuffer batch{};
        check(vkAllocateCommandBuffers(device,&request,&batch),"command buffer");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(batch,&begin),"begin");
        vkCmdBindPipeline(batch,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);
        vkCmdBindDescriptorSets(batch,VK_PIPELINE_BIND_POINT_COMPUTE,pipelineLayout,0,1,&set,0,nullptr);
        vkCmdDispatch(batch,(side+7)/8,(side+7)/8,1);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(batch,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
            0,1,&barrier,0,nullptr,0,nullptr);
        check(vkEndCommandBuffer(batch),"end");
        VkFenceCreateInfo completion{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(vkCreateFence(device,&completion,nullptr,&fence),"fence");
        VkSubmitInfo work{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        work.commandBufferCount=1;
        work.pCommandBuffers=&batch;
        check(vkQueueSubmit(queue,1,&work,fence),"submit");
        check(vkWaitForFences(device,1,&fence,VK_TRUE,10'000'000'000ull),"wait");
        if (errors.load()) throw std::runtime_error("Material graph failed Vulkan validation");
        std::memcpy(output.data(),buffers[1].data,output.size_bytes());
    }
};
}

void cosmicStudioMaterialCheck(std::span<const uint32_t> code,uint32_t side,std::span<const float> inputs,
                               std::span<float> output,bool validate) {
    Baker baker;
    baker.start(validate);
    baker.bake(code,side,inputs,output);
}
