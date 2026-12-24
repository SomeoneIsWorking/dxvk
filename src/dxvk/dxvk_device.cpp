#include "dxvk_device.h"
#include "dxvk_instance.h"
#include "dxvk_shader_cache.h"
#include "dxvk_shader_ir.h"

namespace dxvk {
  
  DxvkDevice::DxvkDevice(
    const Rc<DxvkInstance>&         instance,
    const Rc<DxvkAdapter>&          adapter,
    const Rc<vk::DeviceFn>&         vkd,
    const DxvkDeviceCapabilities&   caps,
    const DxvkDeviceQueueSet&       queues,
    const DxvkQueueCallback&        queueCallback)
  : m_options           (instance->options()),
    m_instance          (instance),
    m_adapter           (adapter),
    m_vkd               (vkd),
    m_debugFlags        (instance->debugFlags()),
    m_queues            (queues),
    m_features          (caps.getFeatures()),
    m_properties        (caps.getProperties()),
    m_perfHints         (getPerfHints()),
    m_renderPasses      (m_features.vk13.dynamicRendering ? nullptr : std::make_unique<DxvkRenderPassCache>(this)),
    m_objects           (this),
    m_checkpoints       (this),
    m_submissionQueue   (this, queueCallback) {
    unloadDisabledCommands();

    if (adapter->kmtLocal()) {
      D3DKMT_CREATEDEVICE create = { };
      create.hAdapter = adapter->kmtLocal();
      if (D3DKMTCreateDevice(&create))
        Logger::warn("Failed to create D3DKMT device");
      else
        m_kmtLocal = create.hDevice;
    }

    determineShaderOptions();

    if (env::getEnvVar("DXVK_SHADER_CACHE") != "0" && DxvkShader::getShaderDumpPath().empty())
      m_shaderCache = DxvkShaderCache::getInstance();

    logBindingModel();
  }
  
  
  DxvkDevice::~DxvkDevice() {
    if (m_kmtLocal) {
      D3DKMT_DESTROYDEVICE destroy = { };
      destroy.hDevice = m_kmtLocal;
      D3DKMTDestroyDevice(&destroy);
    }

    // If we are being destroyed during/after DLL process detachment
    // from TerminateProcess, etc, our CS threads are already destroyed
    // and we cannot synchronize against them.
    // The best we can do is just wait for the Vulkan device to be idle.
    if (this_thread::isInModuleDetachment())
      return;

    // Wait for all pending Vulkan commands to be
    // executed before we destroy any resources.
    this->waitForIdle();

    // Stop workers explicitly in order to prevent
    // access to structures that are being destroyed.
    m_objects.pipelineManager().stopWorkerThreads();
  }


  VkSubresourceLayout DxvkDevice::queryImageSubresourceLayout(
    const DxvkImageCreateInfo&        createInfo,
    const VkImageSubresource&         subresource) {
    VkImageFormatListCreateInfo formatList = { VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO };

    VkImageCreateInfo info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    info.flags = createInfo.flags;
    info.imageType = createInfo.type;
    info.format = createInfo.format;
    info.extent = createInfo.extent;
    info.mipLevels = createInfo.mipLevels;
    info.arrayLayers = createInfo.numLayers;
    info.samples = createInfo.sampleCount;
    info.tiling = VK_IMAGE_TILING_LINEAR;
    info.usage = createInfo.usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_PREINITIALIZED;

    if (createInfo.viewFormatCount && (createInfo.viewFormatCount > 1u || createInfo.viewFormats[0] != createInfo.format)) {
      formatList.viewFormatCount = createInfo.viewFormatCount;
      formatList.pViewFormats = createInfo.viewFormats;

      info.pNext = &formatList;
    }

    VkImageSubresource2KHR subresourceInfo = { VK_STRUCTURE_TYPE_IMAGE_SUBRESOURCE_2_KHR };
    subresourceInfo.imageSubresource = subresource;

    VkDeviceImageSubresourceInfoKHR query = { VK_STRUCTURE_TYPE_DEVICE_IMAGE_SUBRESOURCE_INFO_KHR };
    query.pCreateInfo = &info;
    query.pSubresource = &subresourceInfo;

    VkSubresourceLayout2KHR layout = { VK_STRUCTURE_TYPE_SUBRESOURCE_LAYOUT_2_KHR };
    m_vkd->vkGetDeviceImageSubresourceLayoutKHR(m_vkd->device(), &query, &layout);
    return layout.subresourceLayout;
  }


  bool DxvkDevice::isUnifiedMemoryArchitecture() const {
    return m_adapter->isUnifiedMemoryArchitecture();
  }


  void DxvkDevice::unloadDisabledCommands() {
    // The loader also resolves promoted commands under their extension
    // names, which a driver may return for an extension left disabled
    auto& vk = *m_vkd;

    if (!m_features.extExtendedDynamicState.extendedDynamicState) {
      vk.vkCmdBindVertexBuffers2 = nullptr;
      vk.vkCmdSetCullMode = nullptr;
      vk.vkCmdSetDepthBoundsTestEnable = nullptr;
      vk.vkCmdSetDepthCompareOp = nullptr;
      vk.vkCmdSetDepthTestEnable = nullptr;
      vk.vkCmdSetDepthWriteEnable = nullptr;
      vk.vkCmdSetFrontFace = nullptr;
      vk.vkCmdSetPrimitiveTopology = nullptr;
      vk.vkCmdSetScissorWithCount = nullptr;
      vk.vkCmdSetStencilOp = nullptr;
      vk.vkCmdSetStencilTestEnable = nullptr;
      vk.vkCmdSetViewportWithCount = nullptr;
    }

    if (!m_features.extExtendedDynamicState2.extendedDynamicState2) {
      vk.vkCmdSetRasterizerDiscardEnable = nullptr;
      vk.vkCmdSetDepthBiasEnable = nullptr;
      vk.vkCmdSetPrimitiveRestartEnable = nullptr;
    }

    if (!m_features.vk13.dynamicRendering) {
      vk.vkCmdBeginRendering = nullptr;
      vk.vkCmdEndRendering = nullptr;
    }
  }


  bool DxvkDevice::canUseGraphicsPipelineLibrary() const {
    // Without graphicsPipelineLibraryIndependentInterpolationDecoration, we
    // cannot use this effectively in many games since no client API provides
    // interpoation qualifiers in vertex shaders.
    // Libraries leave the extended dynamic state and attachments to the command buffer
    return m_features.extGraphicsPipelineLibrary.graphicsPipelineLibrary
        && m_properties.extGraphicsPipelineLibrary.graphicsPipelineLibraryIndependentInterpolationDecoration
        && m_features.extExtendedDynamicState.extendedDynamicState
        && m_features.extExtendedDynamicState2.extendedDynamicState2
        && m_features.vk13.dynamicRendering
        && m_options.enableGraphicsPipelineLibrary != Tristate::False;
  }


  bool DxvkDevice::canUseSampleLocations(VkSampleCountFlags samples) const {
    return (m_features.extSampleLocations)
        && (m_features.extExtendedDynamicState3.extendedDynamicState3SampleLocationsEnable)
        && (m_properties.extSampleLocations.variableSampleLocations)
        && (m_properties.extSampleLocations.sampleLocationSampleCounts & samples) == samples;
  }


  bool DxvkDevice::canUseMixedSamples(const Rc<DxvkShader>& shader) const {
    if (!shader || !(shader->metadata().flags.test(DxvkShaderFlag::UsesSampleMask)))
      return false;

    // Per-attachment sample counts chain onto the pipeline's rendering info
    if (!m_features.vk13.dynamicRendering)
      return false;

    return m_features.amdMixedAttachmentSamples
        || m_features.nvFramebufferMixedSamples;
  }


  bool DxvkDevice::mustTrackPipelineLifetime() const {
    switch (m_options.trackPipelineLifetime) {
      case Tristate::True:
        return canUseGraphicsPipelineLibrary();

      case Tristate::False:
        return false;

      default:
      case Tristate::Auto:
        if (!env::is32BitHostPlatform() || !canUseGraphicsPipelineLibrary())
          return false;

        // Disable lifetime tracking for drivers that do not have any
        // significant issues with 32-bit address space to begin with
        if (m_adapter->matchesDriver(VK_DRIVER_ID_MESA_RADV_KHR))
          return false;

        return true;
    }
  }


  DxvkFramebufferSize DxvkDevice::getDefaultFramebufferSize() const {
    return DxvkFramebufferSize {
      m_properties.core.properties.limits.maxFramebufferWidth,
      m_properties.core.properties.limits.maxFramebufferHeight,
      m_properties.core.properties.limits.maxFramebufferLayers };
  }


  VkPipelineStageFlags DxvkDevice::getShaderPipelineStages() const {
    VkPipelineStageFlags result = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT
                                | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT
                                | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    
    if (m_features.core.features.geometryShader)
      result |= VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT;
    
    if (m_features.core.features.tessellationShader) {
      result |= VK_PIPELINE_STAGE_TESSELLATION_CONTROL_SHADER_BIT
             |  VK_PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT;
    }

    return result;
  }
  
  
  Rc<DxvkCommandList> DxvkDevice::createCommandList() {
    return m_recycledCommandLists.retrieveObject(this);
  }


  Rc<DxvkContext> DxvkDevice::createContext() {
    return new DxvkContext(this);
  }


  Rc<DxvkEvent> DxvkDevice::createGpuEvent() {
    return new DxvkEvent(this);
  }


  Rc<DxvkQuery> DxvkDevice::createGpuQuery(
          VkQueryType           type,
          VkQueryControlFlags   flags,
          uint32_t              index) {
    return new DxvkQuery(this, type, flags, index);
  }


  Rc<DxvkGpuQuery> DxvkDevice::createRawQuery(
          VkQueryType           type) {
    return m_objects.queryPool().allocQuery(type);
  }


  Rc<DxvkFence> DxvkDevice::createFence(
    const DxvkFenceCreateInfo& fenceInfo) {
    return new DxvkFence(this, fenceInfo);
  }


  Rc<DxvkBuffer> DxvkDevice::createBuffer(
    const DxvkBufferCreateInfo& createInfo,
          VkMemoryPropertyFlags memoryType) {
    return new DxvkBuffer(this, createInfo, m_objects.memoryManager(), memoryType);
  }
  
  
  Rc<DxvkImage> DxvkDevice::createImage(
    const DxvkImageCreateInfo&  createInfo,
          VkMemoryPropertyFlags memoryType) {
    VkFormat decoded = m_adapter->getDecodedImageFormat(createInfo.format, createInfo.type);

    if (!decoded)
      return new DxvkImage(this, createInfo, m_objects.memoryManager(), memoryType);

    // The image holds decoded texels, which uploads render
    // into, or the blocks that uploads encode them to
    bool isAstc = lookupFormatInfo(decoded)->flags.test(DxvkFormatFlag::BlockCompressed);

    DxvkImageCreateInfo decodedInfo = createInfo;
    decodedInfo.dataFormat = createInfo.format;
    decodedInfo.format = decoded;
    decodedInfo.flags &= ~(VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT);

    if (!isAstc)
      decodedInfo.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

    small_vector<VkFormat, 4u> viewFormats;

    for (uint32_t i = 0u; i < createInfo.viewFormatCount; i++) {
      VkFormat viewFormat = isAstc
        ? getBcAstcFormat(createInfo.viewFormats[i])
        : getBcDecodedFormat(createInfo.viewFormats[i]);
      viewFormats.push_back(viewFormat ? viewFormat : createInfo.viewFormats[i]);
    }

    decodedInfo.viewFormats = viewFormats.data();
    return new DxvkImage(this, decodedInfo, m_objects.memoryManager(), memoryType);
  }
  
  
  Rc<DxvkSampler> DxvkDevice::createSampler(
    const DxvkSamplerKey&         createInfo) {
    return m_objects.samplerPool().createSampler(createInfo);
  }


  DxvkLocalAllocationCache DxvkDevice::createAllocationCache(
          VkBufferUsageFlags    bufferUsage,
          VkMemoryPropertyFlags propertyFlags) {
    return m_objects.memoryManager().createAllocationCache(bufferUsage, propertyFlags);
  }


  Rc<DxvkSparsePageAllocator> DxvkDevice::createSparsePageAllocator() {
    return new DxvkSparsePageAllocator(m_objects.memoryManager());
  }


  const DxvkPipelineLayout* DxvkDevice::createBuiltInPipelineLayout(
          DxvkPipelineLayoutFlags         flags,
          VkShaderStageFlags              pushDataStages,
          VkDeviceSize                    pushDataSize,
          uint32_t                        bindingCount,
    const DxvkDescriptorSetLayoutBinding* bindings) {
    DxvkPipelineLayoutKey key(DxvkPipelineLayoutType::BuiltIn, flags);

    if (pushDataSize) {
      key.addStages(pushDataStages);

      DxvkPushDataBlock pushData(pushDataStages,
        0u, pushDataSize, sizeof(uint32_t), 0u);

      key.addPushData(pushData);
    }

    if (bindingCount) {
      DxvkDescriptorSetLayoutKey setLayoutKey;

      for (uint32_t i = 0; i < bindingCount; i++) {
        key.addStages(bindings[i].getStageMask());
        setLayoutKey.add(bindings[i]);
      }

      const auto* layout = m_objects.pipelineManager().createDescriptorSetLayout(setLayoutKey);
      key.setDescriptorSetLayouts(1, &layout);
    }

    return m_objects.pipelineManager().createPipelineLayout(key);
  }


  /**
   * \brief Shader stages as a device without maintenance5 takes them
   *
   * Copies the stage infos and replaces each inline shader module
   * info with a shader module, destroyed with this object.
   */
  class DxvkShaderModuleStages {

  public:

    DxvkShaderModuleStages(
      const Rc<vk::DeviceFn>&                 vkd,
            uint32_t                          stageCount,
      const VkPipelineShaderStageCreateInfo*  stages)
    : m_vkd(vkd), m_stages(stages, stages + stageCount) {
      for (auto& stage : m_stages) {
        auto moduleInfo = static_cast<const VkShaderModuleCreateInfo*>(stage.pNext);

        if (stage.module || !moduleInfo || moduleInfo->sType != VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO)
          continue;

        VkResult vr = m_vkd->vkCreateShaderModule(m_vkd->device(), moduleInfo, nullptr, &stage.module);

        if (vr)
          throw DxvkError(str::format("Failed to create shader module: ", vr));

        m_modules.push_back(stage.module);
        stage.pNext = moduleInfo->pNext;
      }
    }

    ~DxvkShaderModuleStages() {
      for (auto module : m_modules)
        m_vkd->vkDestroyShaderModule(m_vkd->device(), module, nullptr);
    }

    const VkPipelineShaderStageCreateInfo* stages() const {
      return m_stages.data();
    }

  private:

    Rc<vk::DeviceFn>                                  m_vkd;
    std::vector<VkPipelineShaderStageCreateInfo>      m_stages;
    small_vector<VkShaderModule, 5u>                  m_modules;

  };


  static void lowerPipelineCreateFlags(const void*& pNext, VkPipelineCreateFlags& flags) {
    auto flagsInfo = static_cast<const VkPipelineCreateFlags2CreateInfo*>(pNext);

    if (!flagsInfo || flagsInfo->sType != VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO)
      return;

    if (flagsInfo->flags >> 32u)
      throw DxvkError(str::format("Pipeline create flags 0x", std::hex, flagsInfo->flags, " need maintenance5"));

    flags |= VkPipelineCreateFlags(flagsInfo->flags);
    pNext = flagsInfo->pNext;
  }


  VkResult DxvkDevice::createGraphicsPipeline(
    const VkGraphicsPipelineCreateInfo&   info,
          VkPipeline*                     pipeline) const {
    VkGraphicsPipelineCreateInfo legacyInfo = info;
    VkPipelineCreateFlags2CreateInfo flagsInfo = { };

    if (m_renderPasses)
      lowerPipelineRendering(legacyInfo, flagsInfo);

    if (m_features.khrMaintenance5.maintenance5)
      return m_vkd->vkCreateGraphicsPipelines(m_vkd->device(), VK_NULL_HANDLE, 1, &legacyInfo, nullptr, pipeline);

    lowerPipelineCreateFlags(legacyInfo.pNext, legacyInfo.flags);

    DxvkShaderModuleStages stages(m_vkd, info.stageCount, info.pStages);
    legacyInfo.pStages = stages.stages();

    return m_vkd->vkCreateGraphicsPipelines(m_vkd->device(), VK_NULL_HANDLE, 1, &legacyInfo, nullptr, pipeline);
  }


  void DxvkDevice::lowerPipelineRendering(
          VkGraphicsPipelineCreateInfo&     info,
          VkPipelineCreateFlags2CreateInfo& flagsInfo) const {
    // The rendering info leads the chain, after the flags if there are any
    auto next = static_cast<const VkBaseInStructure*>(info.pNext);
    auto flags = next && next->sType == VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO
      ? reinterpret_cast<const VkPipelineCreateFlags2CreateInfo*>(next) : nullptr;

    if (flags)
      next = next->pNext;

    VkPipelineRenderingCreateInfo noAttachments = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
    const VkPipelineRenderingCreateInfo* rendering = &noAttachments;

    if (next && next->sType == VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO) {
      rendering = reinterpret_cast<const VkPipelineRenderingCreateInfo*>(next);
      next = next->pNext;
    }

    VkSampleCountFlagBits samples = info.pMultisampleState
      ? info.pMultisampleState->rasterizationSamples
      : VK_SAMPLE_COUNT_1_BIT;

    info.renderPass = m_renderPasses->getCompatibleRenderPass(*rendering, samples);
    info.subpass = 0u;

    if (flags) {
      flagsInfo = *flags;
      flagsInfo.pNext = next;
      info.pNext = &flagsInfo;
    } else {
      info.pNext = next;
    }
  }


  VkResult DxvkDevice::createComputePipeline(
    const VkComputePipelineCreateInfo&    info,
          VkPipeline*                     pipeline) const {
    if (m_features.khrMaintenance5.maintenance5)
      return m_vkd->vkCreateComputePipelines(m_vkd->device(), VK_NULL_HANDLE, 1, &info, nullptr, pipeline);

    VkComputePipelineCreateInfo legacyInfo = info;
    lowerPipelineCreateFlags(legacyInfo.pNext, legacyInfo.flags);

    DxvkShaderModuleStages stages(m_vkd, 1u, &info.stage);
    legacyInfo.stage = *stages.stages();

    return m_vkd->vkCreateComputePipelines(m_vkd->device(), VK_NULL_HANDLE, 1, &legacyInfo, nullptr, pipeline);
  }


  VkPipeline DxvkDevice::createBuiltInComputePipeline(
    const DxvkPipelineLayout*             layout,
    const util::DxvkBuiltInShaderStage&   stage) {
    auto mappingInfo = layout->getMappingInfo();

    VkShaderModuleCreateInfo moduleInfo = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    moduleInfo.codeSize = stage.size;
    moduleInfo.pCode = stage.code;

    if (canUseDescriptorHeap())
      moduleInfo.pNext = &mappingInfo;

    VkPipelineCreateFlags2CreateInfo pipelineFlags = { VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO };

    if (canUseDescriptorHeap())
      pipelineFlags.flags |= VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT;

    if (canUseDescriptorBuffer())
      pipelineFlags.flags |= VK_PIPELINE_CREATE_2_DESCRIPTOR_BUFFER_BIT_EXT;

    VkComputePipelineCreateInfo pipelineInfo = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    pipelineInfo.layout = layout->getPipelineLayout();
    pipelineInfo.basePipelineIndex = -1;

    if (pipelineFlags.flags)
      pipelineFlags.pNext = std::exchange(pipelineInfo.pNext, &pipelineFlags);

    VkPipelineShaderStageCreateInfo& stageInfo = pipelineInfo.stage;
    stageInfo = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, &moduleInfo };
    stageInfo.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    stageInfo.pName = "main";
    stageInfo.pSpecializationInfo = stage.spec;

    VkPipeline pipeline = VK_NULL_HANDLE;

    VkResult vr = createComputePipeline(pipelineInfo, &pipeline);

    if (vr)
      throw DxvkError(str::format("Failed to create built-in compute pipeline: ", vr));

    return pipeline;
  }


  VkPipeline DxvkDevice::createBuiltInGraphicsPipeline(
    const DxvkPipelineLayout*             layout,
    const util::DxvkBuiltInGraphicsState& state) {
    constexpr size_t MaxStages = 3u;

    auto mappingInfo = layout->getMappingInfo();

    // Build shader stage infos
    small_vector<std::pair<VkShaderStageFlagBits, util::DxvkBuiltInShaderStage>, MaxStages> stages;

    if (state.vs.code) stages.push_back({ VK_SHADER_STAGE_VERTEX_BIT,   state.vs });
    if (state.gs.code) stages.push_back({ VK_SHADER_STAGE_GEOMETRY_BIT, state.gs });
    if (state.fs.code) stages.push_back({ VK_SHADER_STAGE_FRAGMENT_BIT, state.fs });

    small_vector<VkShaderModuleCreateInfo, MaxStages> moduleInfos;

    for (size_t i = 0; i < stages.size(); i++) {
      auto& info = moduleInfos.emplace_back();
      info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
      info.codeSize = stages[i].second.size;
      info.pCode = stages[i].second.code;

      if (canUseDescriptorHeap())
        info.pNext = &mappingInfo;
    }

    small_vector<VkPipelineShaderStageCreateInfo, MaxStages> stageInfos;

    for (size_t i = 0; i < stages.size(); i++) {
      auto& info = stageInfos.emplace_back();
      info.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
      info.pNext = &moduleInfos[i];
      info.stage = stages[i].first;
      info.pName = "main";
      info.pSpecializationInfo = stages[i].second.spec;
    }

    // Attachment format infos, useful to set up state
    auto depthFormatInfo = lookupFormatInfo(state.depthFormat);

    // Find highest non-null color attachment
    uint32_t colorAttachmentCount = 0u;

    for (uint32_t i = 0u; i < MaxNumRenderTargets; i++) {
      if (state.colorFormats[i])
        colorAttachmentCount = i + 1u;
    }

    // Default vertex input state
    VkPipelineVertexInputStateCreateInfo viState = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };

    // Default input assembly state using triangle list
    VkPipelineInputAssemblyStateCreateInfo iaState = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    iaState.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    // Default viewport state, needs to be defined even if everything is dynamic
    VkPipelineViewportStateCreateInfo vpState = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };

    // Default rasterization state
    VkPipelineRasterizationStateCreateInfo rsState = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rsState.cullMode          = VK_CULL_MODE_NONE;
    rsState.frontFace         = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rsState.polygonMode       = VK_POLYGON_MODE_FILL;
    rsState.depthClampEnable  = state.depthFormat != VK_FORMAT_UNDEFINED;
    rsState.lineWidth         = 1.0f;

    // Multisample state. Enables rendering to all samples at once.
    uint32_t sampleMask = (1u << uint32_t(state.sampleCount)) - 1u;

    VkPipelineMultisampleStateCreateInfo msState = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    msState.rasterizationSamples  = state.sampleCount;
    msState.pSampleMask           = &sampleMask;
    msState.sampleShadingEnable   = VK_FALSE;
    msState.minSampleShading      = 1.0f;

    // Default depth-stencil state, enables depth and stencil write-through
    VkPipelineDepthStencilStateCreateInfo dsState = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };

    if (state.depthFormat && (depthFormatInfo->aspectMask & VK_IMAGE_ASPECT_DEPTH_BIT)) {
      dsState.depthTestEnable   = VK_TRUE;
      dsState.depthWriteEnable  = VK_TRUE;
      dsState.depthCompareOp    = VK_COMPARE_OP_ALWAYS;
    }

    if (state.depthFormat && (depthFormatInfo->aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT)) {
      VkStencilOpState stencil = { };
      stencil.passOp      = VK_STENCIL_OP_REPLACE;
      stencil.failOp      = VK_STENCIL_OP_REPLACE;
      stencil.depthFailOp = VK_STENCIL_OP_REPLACE;
      stencil.compareOp   = VK_COMPARE_OP_ALWAYS;
      stencil.compareMask = 0xffffffffu;
      stencil.writeMask   = 0xffffffffu;

      dsState.stencilTestEnable = VK_TRUE;
      dsState.front       = stencil;
      dsState.back        = stencil;
    }

    // Default blend state, only used if color attachments are present
    std::array<VkPipelineColorBlendAttachmentState, MaxNumRenderTargets> cbAttachments = { };

    for (auto& cbAttachment : cbAttachments) {
      cbAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT
                                  | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    }

    VkPipelineColorBlendStateCreateInfo cbState = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    cbState.attachmentCount = colorAttachmentCount;
    cbState.pAttachments = state.cbAttachment ? state.cbAttachment : cbAttachments.data();

    // Prepare dynamic states
    small_vector<VkDynamicState, 4> dynamicStates;

    if (m_features.extExtendedDynamicState.extendedDynamicState) {
      dynamicStates.push_back(VK_DYNAMIC_STATE_VIEWPORT_WITH_COUNT);
      dynamicStates.push_back(VK_DYNAMIC_STATE_SCISSOR_WITH_COUNT);
    } else {
      // Built-in passes draw with one viewport
      vpState.viewportCount = 1u;
      vpState.scissorCount = 1u;

      dynamicStates.push_back(VK_DYNAMIC_STATE_VIEWPORT);
      dynamicStates.push_back(VK_DYNAMIC_STATE_SCISSOR);
    }

    for (uint32_t i = 0; i < state.dynamicStateCount; i++)
      dynamicStates.push_back(state.dynamicStates[i]);

    VkPipelineDynamicStateCreateInfo dyState = { VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dyState.dynamicStateCount = dynamicStates.size();
    dyState.pDynamicStates = dynamicStates.data();

    // Build rendering attachment info
    VkPipelineRenderingCreateInfo renderingInfo = { VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };

    if (colorAttachmentCount) {
      renderingInfo.colorAttachmentCount = colorAttachmentCount;
      renderingInfo.pColorAttachmentFormats = state.colorFormats.data();
    }

    if (state.depthFormat && (depthFormatInfo->aspectMask & VK_IMAGE_ASPECT_DEPTH_BIT))
      renderingInfo.depthAttachmentFormat = state.depthFormat;

    if (state.depthFormat && (depthFormatInfo->aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT))
      renderingInfo.stencilAttachmentFormat = state.depthFormat;

    VkPipelineCreateFlags2CreateInfo pipelineFlags = { VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO };

    if (canUseDescriptorHeap())
      pipelineFlags.flags |= VK_PIPELINE_CREATE_2_DESCRIPTOR_HEAP_BIT_EXT;

    if (canUseDescriptorBuffer())
      pipelineFlags.flags |= VK_PIPELINE_CREATE_2_DESCRIPTOR_BUFFER_BIT_EXT;

    VkGraphicsPipelineCreateInfo pipelineInfo = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &renderingInfo };
    pipelineInfo.stageCount = stageInfos.size();
    pipelineInfo.pStages = stageInfos.data();
    pipelineInfo.pVertexInputState = state.viState ? state.viState : &viState;
    pipelineInfo.pInputAssemblyState = state.iaState ? state.iaState : &iaState;
    pipelineInfo.pViewportState = &vpState;
    pipelineInfo.pRasterizationState = state.rsState ? state.rsState : &rsState;
    pipelineInfo.pMultisampleState = &msState;
    pipelineInfo.pDepthStencilState = state.depthFormat ? (state.dsState ? state.dsState : &dsState) : nullptr;
    pipelineInfo.pColorBlendState = colorAttachmentCount ? &cbState : nullptr;
    pipelineInfo.pDynamicState = &dyState;
    pipelineInfo.layout = layout->getPipelineLayout();
    pipelineInfo.basePipelineIndex = -1;

    if (pipelineFlags.flags)
      pipelineFlags.pNext = std::exchange(pipelineInfo.pNext, &pipelineFlags);

    VkPipeline pipeline = VK_NULL_HANDLE;

    VkResult vr = createGraphicsPipeline(pipelineInfo, &pipeline);

    if (vr)
      throw DxvkError(str::format("Failed to create built-in graphics pipeline: ", vr));

    return pipeline;
  }


  DxvkStatCounters DxvkDevice::getStatCounters() {
    DxvkPipelineCount pipe = m_objects.pipelineManager().getPipelineCount();
    DxvkPipelineWorkerStats workers = m_objects.pipelineManager().getWorkerStats();
    
    DxvkStatCounters result;
    result.setCtr(DxvkStatCounter::PipeCountGraphics, pipe.numGraphicsPipelines);
    result.setCtr(DxvkStatCounter::PipeCountLibrary,  pipe.numGraphicsLibraries);
    result.setCtr(DxvkStatCounter::PipeCountCompute,  pipe.numComputePipelines);
    result.setCtr(DxvkStatCounter::PipeTasksDone,     workers.tasksCompleted);
    result.setCtr(DxvkStatCounter::PipeTasksTotal,    workers.tasksTotal);
    result.setCtr(DxvkStatCounter::GpuIdleTicks,      m_submissionQueue.gpuIdleTicks());

    std::lock_guard<sync::Spinlock> lock(m_statLock);
    result.merge(m_statCounters);
    return result;
  }
  
  
  Rc<DxvkShader> DxvkDevice::createCachedShader(
    const std::string&                    name,
    const DxvkIrShaderCreateInfo&         createInfo,
    const Rc<DxvkIrShaderConverter>&      converter) {
    Rc<DxvkIrShader> shader = nullptr;

    if (m_shaderCache && !converter)
      shader = m_shaderCache->lookupShader(name, createInfo);

    if (!shader && converter) {
      shader = new DxvkIrShader(createInfo, converter);

      if (m_shaderCache)
        m_shaderCache->addShader(shader);
    }

    return shader;
  }


  Rc<DxvkBuffer> DxvkDevice::importBuffer(
    const DxvkBufferCreateInfo& createInfo,
    const DxvkBufferImportInfo& importInfo,
          VkMemoryPropertyFlags memoryType) {
    return new DxvkBuffer(this, createInfo,
      importInfo, m_objects.memoryManager(), memoryType);
  }


  Rc<DxvkImage> DxvkDevice::importImage(
    const DxvkImageCreateInfo&  createInfo,
          VkImage               image,
          VkMemoryPropertyFlags memoryType) {
    return new DxvkImage(this, createInfo, image,
      m_objects.memoryManager(), memoryType);
  }


  DxvkMemoryStats DxvkDevice::getMemoryStats(uint32_t heap) {
    return m_objects.memoryManager().getMemoryStats(heap);
  }


  DxvkSharedAllocationCacheStats DxvkDevice::getMemoryAllocationStats(DxvkMemoryAllocationStats& stats) {
    m_objects.memoryManager().getAllocationStats(stats);
    return m_objects.memoryManager().getAllocationCacheStats();
  }


  uint32_t DxvkDevice::getCurrentFrameId() const {
    return m_statCounters.getCtr(DxvkStatCounter::QueuePresentCount);
  }
  
  
  void DxvkDevice::registerShader(const Rc<DxvkShader>& shader) {
    m_objects.pipelineManager().registerShader(shader);
  }
  
  
  void DxvkDevice::requestCompileShader(
    const Rc<DxvkShader>&           shader) {
    m_objects.pipelineManager().requestCompileShader(shader);
  }


  void DxvkDevice::presentImage(
    const Rc<Presenter>&            presenter,
          uint64_t                  frameId,
          uint64_t                  latencyFrameId,
          uint32_t                  rectCount,
    const VkRectLayerKHR*           rects) {
    DxvkPresentInfo presentInfo = { };
    presentInfo.presenter = presenter;
    presentInfo.frameId = frameId;
    presentInfo.latencyFrameId = latencyFrameId;

    for (uint32_t i = 0u; i < rectCount; i++)
      presentInfo.rects.push_back(rects[i]);

    m_submissionQueue.present(presentInfo);
    
    std::lock_guard<sync::Spinlock> statLock(m_statLock);
    m_statCounters.addCtr(DxvkStatCounter::QueuePresentCount, 1);
  }


  void DxvkDevice::submitCommandList(
    const Rc<DxvkCommandList>&      commandList,
          uint64_t                  submissionId) {
    DxvkSubmitInfo submitInfo = { };
    submitInfo.cmdList = commandList;

    m_submissionQueue.submit(submitInfo, submissionId);

    std::lock_guard<sync::Spinlock> statLock(m_statLock);
    m_statCounters.merge(commandList->statCounters());
  }


  void DxvkDevice::setSubmissionTimeout(uint64_t timeout) {
    m_submissionQueue.setSubmissionTimeout(timeout);
  }

  
  void DxvkDevice::waitForSubmission(uint64_t submissionId) {
    m_submissionQueue.synchronizeSubmission(submissionId);
  }


  void DxvkDevice::waitForFence(sync::Fence& fence, uint64_t value) {
    if (fence.value() >= value)
      return;

    auto t0 = dxvk::high_resolution_clock::now();

    fence.wait(value);

    auto t1 = dxvk::high_resolution_clock::now();
    auto us = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0);

    m_statCounters.addCtr(DxvkStatCounter::GpuSyncCount, 1);
    m_statCounters.addCtr(DxvkStatCounter::GpuSyncTicks, us.count());
  }


  void DxvkDevice::waitForResource(const DxvkPagedResource& resource, DxvkAccess access) {
    if (resource.isInUse(access)) {
      auto t0 = dxvk::high_resolution_clock::now();

      m_submissionQueue.synchronizeUntil([&resource, access] {
        return !resource.isInUse(access);
      });

      auto t1 = dxvk::high_resolution_clock::now();
      auto us = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0);

      std::lock_guard<sync::Spinlock> lock(m_statLock);
      m_statCounters.addCtr(DxvkStatCounter::GpuSyncCount, 1);
      m_statCounters.addCtr(DxvkStatCounter::GpuSyncTicks, us.count());
    }
  }
  
  
  void DxvkDevice::waitForIdle() {
    m_submissionQueue.waitForIdle();
    m_submissionQueue.lockDeviceQueue();

    if (m_vkd->vkDeviceWaitIdle(m_vkd->device()) != VK_SUCCESS)
      Logger::err("DxvkDevice: waitForIdle: Operation failed");

    m_submissionQueue.unlockDeviceQueue();
  }
  
  
  DxvkDevicePerfHints DxvkDevice::getPerfHints() {
    DxvkDevicePerfHints hints;

    // RADV properly fuses depth-stencil copies now
    hints.preferFbDepthStencilCopy = m_features.extShaderStencilExport
      && (m_adapter->matchesDriver(VK_DRIVER_ID_MESA_RADV_KHR, Version(), Version(25, 3, 99))
       || m_adapter->matchesDriver(VK_DRIVER_ID_AMD_OPEN_SOURCE_KHR)
       || m_adapter->matchesDriver(VK_DRIVER_ID_AMD_PROPRIETARY_KHR));

    // Older Nvidia drivers sometimes use the wrong format
    // to interpret the clear color in render pass clears.
    hints.renderPassClearFormatBug = m_adapter->matchesDriver(
      VK_DRIVER_ID_NVIDIA_PROPRIETARY, Version(), Version(560, 28, 3));

    // There's a similar bug that affects resolve attachments
    hints.renderPassResolveFormatBug = m_adapter->matchesDriver(
      VK_DRIVER_ID_NVIDIA_PROPRIETARY);

    // On tilers we need to respect render passes some more. Most of
    // these drivers probably can't run DXVK anyway, but might as well
    bool tilerMode = m_adapter->matchesDriver(VK_DRIVER_ID_MESA_TURNIP)
                  || m_adapter->matchesDriver(VK_DRIVER_ID_QUALCOMM_PROPRIETARY)
                  || m_adapter->matchesDriver(VK_DRIVER_ID_MESA_HONEYKRISP)
                  || m_adapter->matchesDriver(VK_DRIVER_ID_MOLTENVK)
                  || m_adapter->matchesDriver(VK_DRIVER_ID_MESA_PANVK)
                  || m_adapter->matchesDriver(VK_DRIVER_ID_ARM_PROPRIETARY)
                  || m_adapter->matchesDriver(VK_DRIVER_ID_MESA_V3DV)
                  || m_adapter->matchesDriver(VK_DRIVER_ID_BROADCOM_PROPRIETARY)
                  || m_adapter->matchesDriver(VK_DRIVER_ID_IMAGINATION_OPEN_SOURCE_MESA)
                  || m_adapter->matchesDriver(VK_DRIVER_ID_IMAGINATION_PROPRIETARY)
                  || m_adapter->matchesDriver(VK_DRIVER_ID_MESA_KOSMICKRISP);

    applyTristate(tilerMode, m_options.tilerMode);
    hints.preferRenderPassOps = tilerMode;
    hints.preferCachedMemory = tilerMode;

    // Compute-based mip generation has some potential for performance
    // regressions or driver issues. Just enable it on Nvidia and RADV
    // (GFX10+) for now, where it is proven to work.
    hints.preferComputeMipGen = (m_adapter->matchesDriver(VK_DRIVER_ID_NVIDIA_PROPRIETARY_KHR)
                             || (m_adapter->matchesDriver(VK_DRIVER_ID_MESA_RADV)
                              && m_properties.vk13.minSubgroupSize == 32u));

    // On AMD we can expect it to be optimal to simply pass the heap offset
    // to descriptor memory through as-is to avoid some ALU. Some other
    // vendors are more sensitive towards knowing descriptor alignment.
    hints.preferDescriptorByteOffsets = m_adapter->matchesDriver(VK_DRIVER_ID_MESA_RADV)
                                     || m_adapter->matchesDriver(VK_DRIVER_ID_AMD_OPEN_SOURCE)
                                     || m_adapter->matchesDriver(VK_DRIVER_ID_AMD_PROPRIETARY);

    return hints;
  }


  void DxvkDevice::recycleCommandList(const Rc<DxvkCommandList>& cmdList) {
    m_recycledCommandLists.returnObject(cmdList);
  }


  uint32_t DxvkDevice::getTexelBufferElementOffset(const DxvkBufferViewKey& key) const {
    if (!key.shaderOffset || !m_shaderOptions.flags.test(DxvkShaderCompileFlag::TexelBufferElementOffsets))
      return 0u;

    VkDeviceSize remainder = key.offset % m_properties.core.properties.limits.minTexelBufferOffsetAlignment;
    VkDeviceSize elementSize = lookupFormatInfo(key.format)->elementSize;

    // Three-component formats cannot start at an aligned offset
    if (remainder % elementSize)
      return 0u;

    return uint32_t(remainder / elementSize);
  }


  void DxvkDevice::determineShaderOptions() {
    m_shaderOptions.minStorageBufferAlignment =
      m_properties.core.properties.limits.minStorageBufferOffsetAlignment;

    // D3D places buffer views at any dword
    if (m_properties.core.properties.limits.minTexelBufferOffsetAlignment > sizeof(uint32_t))
      m_shaderOptions.flags.set(DxvkShaderCompileFlag::TexelBufferElementOffsets);

    if (m_features.vk12.shaderFloat16)
      m_shaderOptions.flags.set(DxvkShaderCompileFlag::Supports16BitArithmetic);

    if (m_features.core.features.multiViewport)
      m_shaderOptions.flags.set(DxvkShaderCompileFlag::SupportsMultiViewport);

    if (m_features.vk11.storagePushConstant16 && m_features.vk12.storagePushConstant8)
      m_shaderOptions.flags.set(DxvkShaderCompileFlag::SupportsSubDwordPushData);

    // Need to tag typed storage image loads with the format on some devices
    auto r32Features = getFormatFeatures(VK_FORMAT_R32_SFLOAT).optimal
                     & getFormatFeatures(VK_FORMAT_R32_UINT).optimal
                     & getFormatFeatures(VK_FORMAT_R32_SINT).optimal;

    if (!(r32Features & VK_FORMAT_FEATURE_2_STORAGE_READ_WITHOUT_FORMAT_BIT))
      m_shaderOptions.flags.set(DxvkShaderCompileFlag::TypedR32LoadRequiresFormat);

    // Up to the Intel Xe2 GPU architecture, the hardware sin/cos precision was low
    // (but spec compliant) close to zero, which causes rendering issues in some games.
    // Precision close to 0 is significantly improved with Xe3 (arch 30) and newer.
    bool lowerSinCos =
        (m_adapter->matchesDriver(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA)
         || m_adapter->matchesDriver(VK_DRIVER_ID_INTEL_PROPRIETARY_WINDOWS))
         && (!m_features.intelDeviceInfo || m_properties.intelDeviceInfo.deviceIpVersionArch < 30u);
    applyTristate(lowerSinCos, m_options.lowerSinCos);

    if (lowerSinCos)
      m_shaderOptions.flags.set(DxvkShaderCompileFlag::LowerSinCos);

    // RADV generally does the right thing for f32tof16 and int conversions by default
    if (!m_adapter->matchesDriver(VK_DRIVER_ID_MESA_RADV)) {
      m_shaderOptions.flags.set(
        DxvkShaderCompileFlag::LowerFtoI,
        DxvkShaderCompileFlag::LowerF32toF16);
    }

    if (m_features.vk13.shaderZeroInitializeWorkgroupMemory)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsZeroWorkgroupMemory);

    if (m_properties.core.properties.apiVersion >= VK_API_VERSION_1_3)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsSpirv16);

    if (m_features.vk13.shaderDemoteToHelperInvocation)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsDemote);

    // Enable game workarounds
    if (m_options.zeroShaderScratchMemory)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::ZeroScratchMemory);

    // Buffer addresses in push data are 64-bit integers
    if (m_features.core.features.shaderInt64)
      m_shaderOptions.flags.set(DxvkShaderCompileFlag::SupportsInt64);

    if (m_features.extRobustness2.robustBufferAccess2)
      m_shaderOptions.flags.set(DxvkShaderCompileFlag::SupportsRobustBufferAccess2);

    if (m_features.vk13.maintenance4)
      m_shaderOptions.flags.set(DxvkShaderCompileFlag::SupportsWiderOutputs);

    // On AMD, push constant BDA will not be worse than going through a descriptor
    if (m_features.core.features.shaderInt64
     && (m_adapter->matchesDriver(VK_DRIVER_ID_MESA_RADV)
      || m_adapter->matchesDriver(VK_DRIVER_ID_AMD_OPEN_SOURCE)
      || m_adapter->matchesDriver(VK_DRIVER_ID_AMD_PROPRIETARY)))
      m_shaderOptions.flags.set(DxvkShaderCompileFlag::LowerInBoundsCbvToBda);

    // Converting unsigned integers to float should return an unsigned float,
    // but Nvidia drivers prior to 580 don't agree
    if (m_adapter->matchesDriver(VK_DRIVER_ID_NVIDIA_PROPRIETARY, Version(), Version(580u, 0u, 0u)))
      m_shaderOptions.flags.set(DxvkShaderCompileFlag::LowerItoF);

    // Forward UBO device limit as-is
    m_shaderOptions.maxUniformBufferSize = m_properties.core.properties.limits.maxUniformBufferRange;
    m_shaderOptions.maxUniformBufferCount = m_properties.core.properties.limits.maxPerStageDescriptorUniformBuffers < MaxNumUniformBufferSlots
      ? int32_t(m_properties.core.properties.limits.maxPerStageDescriptorUniformBuffers)
      : -1;

    // ANV up to mesa 25.0.2 breaks when we *don't* explicitly write point size
    if (m_adapter->matchesDriver(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA, Version(), Version(25, 0, 3)))
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::ExportPointSize);

    // Point size defaults to 1.0 only with maintenance5
    if (!m_features.khrMaintenance5.maintenance5)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::ExportPointSize);

    if (m_features.nvRawAccessChains.shaderRawAccessChains)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsNvRawAccessChains);

    // Mesa drivers generally optimize large constant arrays to a buffer, some other
    // drivers do not and suffer a significant performance loss. Enable lowering on
    // those drivers.
    if (!m_adapter->matchesDriver(VK_DRIVER_ID_MESA_RADV)
     && !m_adapter->matchesDriver(VK_DRIVER_ID_MESA_NVK)
     && !m_adapter->matchesDriver(VK_DRIVER_ID_MESA_TURNIP)
     && !m_adapter->matchesDriver(VK_DRIVER_ID_MESA_HONEYKRISP)
     && !m_adapter->matchesDriver(VK_DRIVER_ID_MESA_LLVMPIPE)
     && !m_adapter->matchesDriver(VK_DRIVER_ID_INTEL_OPEN_SOURCE_MESA))
      m_shaderOptions.flags.set(DxvkShaderCompileFlag::LowerConstantArrays);

    // Set up float control feature flags
    if (m_properties.vk12.shaderSignedZeroInfNanPreserveFloat16)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsSzInfNanPreserve16);
    if (m_properties.vk12.shaderSignedZeroInfNanPreserveFloat32)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsSzInfNanPreserve32);
    if (m_properties.vk12.shaderSignedZeroInfNanPreserveFloat64)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsSzInfNanPreserve64);

    if (m_properties.vk12.shaderRoundingModeRTEFloat16)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsRte16);
    if (m_properties.vk12.shaderRoundingModeRTEFloat32)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsRte32);
    if (m_properties.vk12.shaderRoundingModeRTEFloat64)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsRte64);

    if (m_properties.vk12.shaderRoundingModeRTZFloat16)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsRtz16);
    if (m_properties.vk12.shaderRoundingModeRTZFloat32)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsRtz32);
    if (m_properties.vk12.shaderRoundingModeRTZFloat64)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsRtz64);

    if (m_properties.vk12.shaderDenormFlushToZeroFloat16)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsDenormFlush16);
    if (m_properties.vk12.shaderDenormFlushToZeroFloat32)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsDenormFlush32);
    if (m_properties.vk12.shaderDenormFlushToZeroFloat64)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsDenormFlush64);

    if (m_properties.vk12.shaderDenormPreserveFloat16)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsDenormPreserve16);
    if (m_properties.vk12.shaderDenormPreserveFloat32)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsDenormPreserve32);
    if (m_properties.vk12.shaderDenormPreserveFloat64)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsDenormPreserve64);

    if (m_properties.vk12.roundingModeIndependence != VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_NONE)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::IndependentRoundMode);

    if (m_properties.vk12.denormBehaviorIndependence != VK_SHADER_FLOAT_CONTROLS_INDEPENDENCE_NONE)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::IndependentDenormMode);

    if (m_features.khrShaderFloatControls2.shaderFloatControls2)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsFloatControls2);

    if (canUseDescriptorHeap())
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsDescriptorHeap);

    // Set up resource indexing flags
    if (m_features.core.features.shaderUniformBufferArrayDynamicIndexing &&
        m_features.core.features.shaderSampledImageArrayDynamicIndexing &&
        m_features.core.features.shaderStorageBufferArrayDynamicIndexing &&
        m_features.core.features.shaderStorageImageArrayDynamicIndexing &&
        m_features.vk12.shaderUniformTexelBufferArrayDynamicIndexing &&
        m_features.vk12.shaderStorageTexelBufferArrayDynamicIndexing &&
        m_features.vk12.shaderUniformBufferArrayNonUniformIndexing &&
        m_features.vk12.shaderSampledImageArrayNonUniformIndexing &&
        m_features.vk12.shaderStorageBufferArrayNonUniformIndexing &&
        m_features.vk12.shaderStorageImageArrayNonUniformIndexing &&
        m_features.vk12.shaderUniformTexelBufferArrayNonUniformIndexing &&
        m_features.vk12.shaderStorageTexelBufferArrayNonUniformIndexing)
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsResourceIndexing);

    // Descriptor heap implicitly also enables resource indexing
    if (canUseDescriptorHeap())
      m_shaderOptions.spirv.set(DxvkShaderSpirvFlag::SupportsResourceIndexing);
  }


  void DxvkDevice::logBindingModel() {
    const char* descriptorModel = "Legacy";

    if (canUseDescriptorHeap())
      descriptorModel = "Descriptor heap";
    else if (canUseDescriptorBuffer())
      descriptorModel = "Descriptor buffer";

    Logger::info(str::format("Binding model: ", descriptorModel));
  }

}
