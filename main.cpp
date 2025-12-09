// CRITICAL: Include order matters!
// 1. Define VK_NO_PROTOTYPES before ANY Vulkan headers
#define VK_NO_PROTOTYPES

// 2. Include volk first (it will include vulkan.h with VK_NO_PROTOTYPES)
#include <volk.h>

// 3. Now include GLFW (it won't try to load Vulkan functions)
#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

// 4. Other Vulkan libraries
#include <VkBootstrap.h>

// 5. VMA needs implementation in ONE .cpp file
#define VMA_IMPLEMENTATION
#include <vk_mem_alloc.h>

#include <iostream>
#include <fstream>
#include <vector>
#include <array>
#include <stdexcept>
#include <memory>

// RAII wrappers for Vulkan cleanup
struct VulkanContext {
    GLFWwindow* window = nullptr;
    vkb::Instance vkbInstance;
    vkb::Device vkbDevice;
    vkb::Swapchain vkbSwapchain;
    VmaAllocator allocator = nullptr;
    
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkRenderPass renderPass = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkCommandPool commandPool = VK_NULL_HANDLE;
    
    struct Buffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VmaAllocation allocation = nullptr;
    } vertexBuffer;
    
    std::vector<VkFramebuffer> framebuffers;
    std::vector<VkCommandBuffer> commandBuffers;
    std::vector<VkSemaphore> imageAvailableSemaphores;
    std::vector<VkSemaphore> renderFinishedSemaphores;
    std::vector<VkFence> inFlightFences;
    
    size_t currentFrame = 0;
    static constexpr size_t MAX_FRAMES_IN_FLIGHT = 2;
    
    ~VulkanContext() {
        if (vkbDevice.device) {
            vkDeviceWaitIdle(vkbDevice.device);
            
            for (auto fence : inFlightFences) vkDestroyFence(vkbDevice.device, fence, nullptr);
            for (auto sem : renderFinishedSemaphores) vkDestroySemaphore(vkbDevice.device, sem, nullptr);
            for (auto sem : imageAvailableSemaphores) vkDestroySemaphore(vkbDevice.device, sem, nullptr);
            for (auto fb : framebuffers) vkDestroyFramebuffer(vkbDevice.device, fb, nullptr);
            
            if (vertexBuffer.buffer) vmaDestroyBuffer(allocator, vertexBuffer.buffer, vertexBuffer.allocation);
            if (commandPool) vkDestroyCommandPool(vkbDevice.device, commandPool, nullptr);
            if (pipeline) vkDestroyPipeline(vkbDevice.device, pipeline, nullptr);
            if (pipelineLayout) vkDestroyPipelineLayout(vkbDevice.device, pipelineLayout, nullptr);
            if (renderPass) vkDestroyRenderPass(vkbDevice.device, renderPass, nullptr);
            if (allocator) vmaDestroyAllocator(allocator);
            
            vkb::destroy_swapchain(vkbSwapchain);
            vkb::destroy_device(vkbDevice);
        }
        
        if (surface && vkbInstance.instance) {
            vkDestroySurfaceKHR(vkbInstance.instance, surface, nullptr);
        }
        
        vkb::destroy_instance(vkbInstance);
        
        if (window) {
            glfwDestroyWindow(window);
            glfwTerminate();
        }
    }
};

std::vector<char> readFile(const std::string& filename) {
    std::ifstream file(filename, std::ios::ate | std::ios::binary);
    if (!file.is_open()) {
        std::cerr << "Failed to open shader file: " << filename << std::endl;
        std::cerr << "Current working directory should contain a 'shaders' folder" << std::endl;
        throw std::runtime_error("Failed to open file: " + filename);
    }
    size_t fileSize = file.tellg();
    std::vector<char> buffer(fileSize);
    file.seekg(0);
    file.read(buffer.data(), fileSize);
    std::cout << "Successfully loaded shader: " << filename << " (" << fileSize << " bytes)" << std::endl;
    return buffer;
}

VkShaderModule createShaderModule(VkDevice device, const std::vector<char>& code) {
    VkShaderModuleCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    createInfo.codeSize = code.size();
    createInfo.pCode = reinterpret_cast<const uint32_t*>(code.data());
    
    VkShaderModule shaderModule;
    if (vkCreateShaderModule(device, &createInfo, nullptr, &shaderModule) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create shader module");
    }
    return shaderModule;
}

void initWindow(VulkanContext& ctx, int width, int height) {
    if (!glfwInit()) throw std::runtime_error("Failed to init GLFW");
    
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
    
    ctx.window = glfwCreateWindow(width, height, "Vulkan Triangle", nullptr, nullptr);
    if (!ctx.window) throw std::runtime_error("Failed to create window");
}

void initVulkan(VulkanContext& ctx) {
    // Initialize volk
    if (volkInitialize() != VK_SUCCESS) {
        throw std::runtime_error("Failed to initialize volk");
    }
    
    // Create instance with vk-bootstrap
    vkb::InstanceBuilder instanceBuilder;
    auto instRet = instanceBuilder
        .set_app_name("Vulkan Triangle")
        .require_api_version(1, 1, 0)
        .use_default_debug_messenger()
        .build();
    
    if (!instRet) throw std::runtime_error("Failed to create instance: " + instRet.error().message());
    ctx.vkbInstance = instRet.value();
    
    volkLoadInstance(ctx.vkbInstance.instance);
    
    // Create surface
    if (glfwCreateWindowSurface(ctx.vkbInstance.instance, ctx.window, nullptr, &ctx.surface) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create surface");
    }
    
    // Select physical device and create logical device
    vkb::PhysicalDeviceSelector selector{ctx.vkbInstance};
    auto physDevRet = selector
        .set_surface(ctx.surface)
        .set_minimum_version(1, 1)
        .require_dedicated_transfer_queue()
        .select();
    
    if (!physDevRet) throw std::runtime_error("Failed to select physical device: " + physDevRet.error().message());
    
    vkb::DeviceBuilder deviceBuilder{physDevRet.value()};
    auto devRet = deviceBuilder.build();
    if (!devRet) throw std::runtime_error("Failed to create device: " + devRet.error().message());
    ctx.vkbDevice = devRet.value();
    
    volkLoadDevice(ctx.vkbDevice.device);
    
    // Create swapchain
    vkb::SwapchainBuilder swapchainBuilder{ctx.vkbDevice};
    auto swapRet = swapchainBuilder
        .set_desired_format({VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
        .set_desired_present_mode(VK_PRESENT_MODE_FIFO_KHR)
        .build();
    
    if (!swapRet) throw std::runtime_error("Failed to create swapchain: " + swapRet.error().message());
    ctx.vkbSwapchain = swapRet.value();
    
    // Create VMA allocator
    VmaVulkanFunctions vulkanFunctions{};
    vulkanFunctions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    vulkanFunctions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
    vulkanFunctions.vkGetPhysicalDeviceProperties = vkGetPhysicalDeviceProperties;
    vulkanFunctions.vkGetPhysicalDeviceMemoryProperties = vkGetPhysicalDeviceMemoryProperties;
    vulkanFunctions.vkAllocateMemory = vkAllocateMemory;
    vulkanFunctions.vkFreeMemory = vkFreeMemory;
    vulkanFunctions.vkMapMemory = vkMapMemory;
    vulkanFunctions.vkUnmapMemory = vkUnmapMemory;
    vulkanFunctions.vkFlushMappedMemoryRanges = vkFlushMappedMemoryRanges;
    vulkanFunctions.vkInvalidateMappedMemoryRanges = vkInvalidateMappedMemoryRanges;
    vulkanFunctions.vkBindBufferMemory = vkBindBufferMemory;
    vulkanFunctions.vkBindImageMemory = vkBindImageMemory;
    vulkanFunctions.vkGetBufferMemoryRequirements = vkGetBufferMemoryRequirements;
    vulkanFunctions.vkGetImageMemoryRequirements = vkGetImageMemoryRequirements;
    vulkanFunctions.vkCreateBuffer = vkCreateBuffer;
    vulkanFunctions.vkDestroyBuffer = vkDestroyBuffer;
    vulkanFunctions.vkCreateImage = vkCreateImage;
    vulkanFunctions.vkDestroyImage = vkDestroyImage;
    vulkanFunctions.vkCmdCopyBuffer = vkCmdCopyBuffer;
    
    VmaAllocatorCreateInfo allocatorInfo{};
    allocatorInfo.instance = ctx.vkbInstance.instance;
    allocatorInfo.physicalDevice = ctx.vkbDevice.physical_device;
    allocatorInfo.device = ctx.vkbDevice.device;
    allocatorInfo.vulkanApiVersion = VK_API_VERSION_1_1;
    allocatorInfo.pVulkanFunctions = &vulkanFunctions;
    
    if (vmaCreateAllocator(&allocatorInfo, &ctx.allocator) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create VMA allocator");
    }
}

void createRenderPass(VulkanContext& ctx) {
    VkAttachmentDescription colorAttachment{};
    colorAttachment.format = ctx.vkbSwapchain.image_format;
    colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    colorAttachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    
    VkAttachmentReference colorAttachmentRef{};
    colorAttachmentRef.attachment = 0;
    colorAttachmentRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorAttachmentRef;
    
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.srcAccessMask = 0;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    
    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = 1;
    renderPassInfo.pAttachments = &colorAttachment;
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = 1;
    renderPassInfo.pDependencies = &dependency;
    
    if (vkCreateRenderPass(ctx.vkbDevice.device, &renderPassInfo, nullptr, &ctx.renderPass) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create render pass");
    }
}

void createGraphicsPipeline(VulkanContext& ctx) {
    auto vertCode = readFile("shaders/triangle.vert.spv");
    auto fragCode = readFile("shaders/triangle.frag.spv");
    
    VkShaderModule vertModule = createShaderModule(ctx.vkbDevice.device, vertCode);
    VkShaderModule fragModule = createShaderModule(ctx.vkbDevice.device, fragCode);
    
    VkPipelineShaderStageCreateInfo vertStageInfo{};
    vertStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    vertStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
    vertStageInfo.module = vertModule;
    vertStageInfo.pName = "main";
    
    VkPipelineShaderStageCreateInfo fragStageInfo{};
    fragStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    fragStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    fragStageInfo.module = fragModule;
    fragStageInfo.pName = "main";
    
    VkPipelineShaderStageCreateInfo shaderStages[] = {vertStageInfo, fragStageInfo};
    
    // Vertex input
    VkVertexInputBindingDescription bindingDesc{};
    bindingDesc.binding = 0;
    bindingDesc.stride = sizeof(float) * 5; // vec2 pos + vec3 color
    bindingDesc.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    
    std::array<VkVertexInputAttributeDescription, 2> attributeDescs{};
    attributeDescs[0].binding = 0;
    attributeDescs[0].location = 0;
    attributeDescs[0].format = VK_FORMAT_R32G32_SFLOAT;
    attributeDescs[0].offset = 0;
    
    attributeDescs[1].binding = 0;
    attributeDescs[1].location = 1;
    attributeDescs[1].format = VK_FORMAT_R32G32B32_SFLOAT;
    attributeDescs[1].offset = sizeof(float) * 2;
    
    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputInfo.vertexBindingDescriptionCount = 1;
    vertexInputInfo.pVertexBindingDescriptions = &bindingDesc;
    vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescs.size());
    vertexInputInfo.pVertexAttributeDescriptions = attributeDescs.data();
    
    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;
    
    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.width = static_cast<float>(ctx.vkbSwapchain.extent.width);
    viewport.height = static_cast<float>(ctx.vkbSwapchain.extent.height);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    
    VkRect2D scissor{};
    scissor.offset = {0, 0};
    scissor.extent = ctx.vkbSwapchain.extent;
    
    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.pViewports = &viewport;
    viewportState.scissorCount = 1;
    viewportState.pScissors = &scissor;
    
    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable = VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = VK_CULL_MODE_BACK_BIT;
    rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_FALSE;
    
    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    
    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    colorBlendAttachment.blendEnable = VK_FALSE;
    
    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable = VK_FALSE;
    colorBlending.attachmentCount = 1;
    colorBlending.pAttachments = &colorBlendAttachment;
    
    VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
    pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    
    if (vkCreatePipelineLayout(ctx.vkbDevice.device, &pipelineLayoutInfo, nullptr, &ctx.pipelineLayout) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create pipeline layout");
    }
    
    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = shaderStages;
    pipelineInfo.pVertexInputState = &vertexInputInfo;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.layout = ctx.pipelineLayout;
    pipelineInfo.renderPass = ctx.renderPass;
    pipelineInfo.subpass = 0;
    
    if (vkCreateGraphicsPipelines(ctx.vkbDevice.device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &ctx.pipeline) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create graphics pipeline");
    }
    
    vkDestroyShaderModule(ctx.vkbDevice.device, vertModule, nullptr);
    vkDestroyShaderModule(ctx.vkbDevice.device, fragModule, nullptr);
}

void createFramebuffers(VulkanContext& ctx) {
    ctx.framebuffers.resize(ctx.vkbSwapchain.image_count);
    
    for (size_t i = 0; i < ctx.vkbSwapchain.image_count; i++) {
        VkImageView attachments[] = {ctx.vkbSwapchain.get_image_views().value()[i]};
        
        VkFramebufferCreateInfo framebufferInfo{};
        framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        framebufferInfo.renderPass = ctx.renderPass;
        framebufferInfo.attachmentCount = 1;
        framebufferInfo.pAttachments = attachments;
        framebufferInfo.width = ctx.vkbSwapchain.extent.width;
        framebufferInfo.height = ctx.vkbSwapchain.extent.height;
        framebufferInfo.layers = 1;
        
        if (vkCreateFramebuffer(ctx.vkbDevice.device, &framebufferInfo, nullptr, &ctx.framebuffers[i]) != VK_SUCCESS) {
            throw std::runtime_error("Failed to create framebuffer");
        }
    }
}

void createVertexBuffer(VulkanContext& ctx) {
    // Triangle vertices: position (x, y) + color (r, g, b)
    std::array<float, 15> vertices = {
         0.0f, -0.5f,  1.0f, 0.0f, 0.0f,  // Top (red)
         0.5f,  0.5f,  0.0f, 1.0f, 0.0f,  // Right (green)
        -0.5f,  0.5f,  0.0f, 0.0f, 1.0f   // Left (blue)
    };
    
    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = sizeof(vertices);
    bufferInfo.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    
    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
    
    if (vmaCreateBuffer(ctx.allocator, &bufferInfo, &allocInfo, &ctx.vertexBuffer.buffer,
                        &ctx.vertexBuffer.allocation, nullptr) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create vertex buffer");
    }
    
    void* data;
    vmaMapMemory(ctx.allocator, ctx.vertexBuffer.allocation, &data);
    memcpy(data, vertices.data(), sizeof(vertices));
    vmaUnmapMemory(ctx.allocator, ctx.vertexBuffer.allocation);
}

void createCommandPool(VulkanContext& ctx) {
    auto queueIndex = ctx.vkbDevice.get_queue_index(vkb::QueueType::graphics);
    if (!queueIndex) throw std::runtime_error("Failed to get graphics queue index");
    
    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.queueFamilyIndex = queueIndex.value();
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    
    if (vkCreateCommandPool(ctx.vkbDevice.device, &poolInfo, nullptr, &ctx.commandPool) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create command pool");
    }
}

void createCommandBuffers(VulkanContext& ctx) {
    ctx.commandBuffers.resize(VulkanContext::MAX_FRAMES_IN_FLIGHT);
    
    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = ctx.commandPool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = static_cast<uint32_t>(ctx.commandBuffers.size());
    
    if (vkAllocateCommandBuffers(ctx.vkbDevice.device, &allocInfo, ctx.commandBuffers.data()) != VK_SUCCESS) {
        throw std::runtime_error("Failed to allocate command buffers");
    }
}

void createSyncObjects(VulkanContext& ctx) {
    ctx.imageAvailableSemaphores.resize(VulkanContext::MAX_FRAMES_IN_FLIGHT);
    ctx.renderFinishedSemaphores.resize(VulkanContext::MAX_FRAMES_IN_FLIGHT);
    ctx.inFlightFences.resize(VulkanContext::MAX_FRAMES_IN_FLIGHT);
    
    VkSemaphoreCreateInfo semaphoreInfo{};
    semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    
    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    
    for (size_t i = 0; i < VulkanContext::MAX_FRAMES_IN_FLIGHT; i++) {
        if (vkCreateSemaphore(ctx.vkbDevice.device, &semaphoreInfo, nullptr, &ctx.imageAvailableSemaphores[i]) != VK_SUCCESS ||
            vkCreateSemaphore(ctx.vkbDevice.device, &semaphoreInfo, nullptr, &ctx.renderFinishedSemaphores[i]) != VK_SUCCESS ||
            vkCreateFence(ctx.vkbDevice.device, &fenceInfo, nullptr, &ctx.inFlightFences[i]) != VK_SUCCESS) {
            throw std::runtime_error("Failed to create sync objects");
        }
    }
}

void recordCommandBuffer(VulkanContext& ctx, VkCommandBuffer commandBuffer, uint32_t imageIndex) {
    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    
    if (vkBeginCommandBuffer(commandBuffer, &beginInfo) != VK_SUCCESS) {
        throw std::runtime_error("Failed to begin recording command buffer");
    }
    
    VkRenderPassBeginInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    renderPassInfo.renderPass = ctx.renderPass;
    renderPassInfo.framebuffer = ctx.framebuffers[imageIndex];
    renderPassInfo.renderArea.offset = {0, 0};
    renderPassInfo.renderArea.extent = ctx.vkbSwapchain.extent;
    
    VkClearValue clearColor = {{{0.0f, 0.0f, 0.0f, 1.0f}}};
    renderPassInfo.clearValueCount = 1;
    renderPassInfo.pClearValues = &clearColor;
    
    vkCmdBeginRenderPass(commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, ctx.pipeline);
    
    VkBuffer vertexBuffers[] = {ctx.vertexBuffer.buffer};
    VkDeviceSize offsets[] = {0};
    vkCmdBindVertexBuffers(commandBuffer, 0, 1, vertexBuffers, offsets);
    
    vkCmdDraw(commandBuffer, 3, 1, 0, 0);
    vkCmdEndRenderPass(commandBuffer);
    
    if (vkEndCommandBuffer(commandBuffer) != VK_SUCCESS) {
        throw std::runtime_error("Failed to record command buffer");
    }
}

void drawFrame(VulkanContext& ctx) {
    vkWaitForFences(ctx.vkbDevice.device, 1, &ctx.inFlightFences[ctx.currentFrame], VK_TRUE, UINT64_MAX);
    
    uint32_t imageIndex;
    VkResult result = vkAcquireNextImageKHR(ctx.vkbDevice.device, ctx.vkbSwapchain.swapchain, UINT64_MAX,
                                             ctx.imageAvailableSemaphores[ctx.currentFrame], VK_NULL_HANDLE, &imageIndex);
    
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        // Swapchain needs recreation (window resize, etc.)
        return;
    } else if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
        throw std::runtime_error("Failed to acquire swapchain image");
    }
    
    vkResetFences(ctx.vkbDevice.device, 1, &ctx.inFlightFences[ctx.currentFrame]);
    
    vkResetCommandBuffer(ctx.commandBuffers[ctx.currentFrame], 0);
    recordCommandBuffer(ctx, ctx.commandBuffers[ctx.currentFrame], imageIndex);
    
    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    
    VkSemaphore waitSemaphores[] = {ctx.imageAvailableSemaphores[ctx.currentFrame]};
    VkPipelineStageFlags waitStages[] = {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = waitSemaphores;
    submitInfo.pWaitDstStageMask = waitStages;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &ctx.commandBuffers[ctx.currentFrame];
    
    VkSemaphore signalSemaphores[] = {ctx.renderFinishedSemaphores[ctx.currentFrame]};
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = signalSemaphores;
    
    auto graphicsQueue = ctx.vkbDevice.get_queue(vkb::QueueType::graphics);
    if (!graphicsQueue) throw std::runtime_error("Failed to get graphics queue");
    
    if (vkQueueSubmit(graphicsQueue.value(), 1, &submitInfo, ctx.inFlightFences[ctx.currentFrame]) != VK_SUCCESS) {
        throw std::runtime_error("Failed to submit draw command buffer");
    }
    
    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = signalSemaphores;
    
    VkSwapchainKHR swapChains[] = {ctx.vkbSwapchain.swapchain};
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = swapChains;
    presentInfo.pImageIndices = &imageIndex;
    
    result = vkQueuePresentKHR(graphicsQueue.value(), &presentInfo);
    
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
        // Swapchain needs recreation
    } else if (result != VK_SUCCESS) {
        throw std::runtime_error("Failed to present swapchain image");
    }
    
    ctx.currentFrame = (ctx.currentFrame + 1) % VulkanContext::MAX_FRAMES_IN_FLIGHT;
}

int main() {
    try {
        VulkanContext ctx;
        
        initWindow(ctx, 800, 600);
        initVulkan(ctx);
        createRenderPass(ctx);
        createGraphicsPipeline(ctx);
        createFramebuffers(ctx);
        createVertexBuffer(ctx);
        createCommandPool(ctx);
        createCommandBuffers(ctx);
        createSyncObjects(ctx);
        
        while (!glfwWindowShouldClose(ctx.window)) {
            glfwPollEvents();
            drawFrame(ctx);
        }
        
        vkDeviceWaitIdle(ctx.vkbDevice.device);
        
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << std::endl;
        return EXIT_FAILURE;
    }
    
    return EXIT_SUCCESS;
}