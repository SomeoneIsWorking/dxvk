#include "dxvk_device.h"

namespace dxvk {
  
  DxvkUnboundResources::DxvkUnboundResources(DxvkDevice* dev)
  : m_hasNullDescriptor(dev->features().extRobustness2.nullDescriptor),
    m_device(dev) {

  }
  
  
  DxvkUnboundResources::~DxvkUnboundResources() {
    
  }


  DxvkResourceBufferInfo DxvkUnboundResources::bufferInfo() {
    if (unlikely(!m_bufferCreated.load())) {
      std::lock_guard lock(m_mutex);

      if (!m_bufferCreated.load()) {
        m_buffer = createBuffer();
        m_bufferCreated.store(true);
      }
    }

    return m_buffer->getSliceInfo();;
  }


  DxvkSamplerDescriptor DxvkUnboundResources::samplerInfo() {
    if (unlikely(!m_samplerCreated.load())) {
      std::lock_guard lock(m_mutex);

      if (!m_samplerCreated.load()) {
        m_sampler = createSampler();
        m_samplerCreated.store(true);
      }
    }

    return m_sampler->getDescriptor();
  }


  DxvkLegacyDescriptor DxvkUnboundResources::legacyDescriptor(
    const DxvkShaderDescriptor&       binding) {
    DxvkLegacyDescriptor result = { };

    if (binding.isUniformBuffer()
     || binding.getDescriptorType() == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
     || binding.getDescriptorType() == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) {
      if (m_hasNullDescriptor) {
        result.buffer.range = VK_WHOLE_SIZE;
      } else {
        auto slice = bufferInfo();
        result.buffer.buffer = slice.buffer;
        result.buffer.offset = slice.offset;
        result.buffer.range = slice.size;
      }

      return result;
    }

    if (m_hasNullDescriptor)
      return result;

    ensureViews();

    const auto& views = m_views[getSampledTypeIndex(binding)];
    auto viewType = binding.getViewType();

    // Aliased declarations have no single view type
    if (viewType == VK_IMAGE_VIEW_TYPE_MAX_ENUM)
      viewType = VK_IMAGE_VIEW_TYPE_2D;

    switch (binding.getDescriptorType()) {
      case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE: {
        const auto& view = binding.isMultisampled() ? views.multisampled : views.sampled[viewType];
        result = view->getDescriptor(view->info().viewType)->legacy;
      } break;

      case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE: {
        const auto& view = views.storage[viewType];
        result = view->getDescriptor(view->info().viewType)->legacy;
      } break;

      case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
        result = views.uniformTexel->getDescriptor(false)->legacy;
        break;

      case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
        result = views.storageTexel->getDescriptor(false)->legacy;
        break;

      default:
        throw DxvkError(str::format("No unbound resource for descriptor type ", binding.getDescriptorType()));
    }

    return result;
  }


  const DxvkDescriptor* DxvkUnboundResources::sampledImageDescriptor(
          VkImageViewType           viewType) {
    if (m_hasNullDescriptor)
      return nullptr;

    ensureViews();

    const auto& view = m_views[0u].sampled[viewType];
    return view->getDescriptor(viewType);
  }


  void DxvkUnboundResources::ensureViews() {
    if (likely(m_viewsCreated.load()))
      return;

    // Texel buffer views use the dummy buffer
    bufferInfo();

    std::lock_guard lock(m_mutex);

    if (!m_viewsCreated.load()) {
      createViews();
      m_viewsCreated.store(true);
    }
  }


  void DxvkUnboundResources::createViews() {
    // Sampled reads return zero in all four components; typed UAV
    // loads declare a single-component format, so storage views do too
    static const std::array<VkFormat, SampledTypeCount> sampledFormats = {
      VK_FORMAT_R32G32B32A32_SFLOAT, VK_FORMAT_R32G32B32A32_UINT, VK_FORMAT_R32G32B32A32_SINT };
    static const std::array<VkFormat, SampledTypeCount> storageFormats = {
      VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32_UINT, VK_FORMAT_R32_SINT };
    static const std::array<VkFormat, SampledTypeCount> multisampledFormats = {
      VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_UINT, VK_FORMAT_R8G8B8A8_SINT };

    constexpr VkImageUsageFlags msUsage = VK_IMAGE_USAGE_SAMPLED_BIT
      | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    auto context = m_device->createContext();
    context->beginRecording(m_device->createCommandList());

    for (uint32_t i = 0u; i < SampledTypeCount; i++) {
      auto& views = m_views[i];

      for (auto usage : { VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_USAGE_STORAGE_BIT }) {
        VkFormat format = usage == VK_IMAGE_USAGE_SAMPLED_BIT ? sampledFormats[i] : storageFormats[i];
        auto& typeViews = usage == VK_IMAGE_USAGE_SAMPLED_BIT ? views.sampled : views.storage;

        auto image1D = createImage(VK_IMAGE_TYPE_1D, format, VK_SAMPLE_COUNT_1_BIT, usage, 1u, 0u);
        auto image2D = createImage(VK_IMAGE_TYPE_2D, format, VK_SAMPLE_COUNT_1_BIT, usage, 6u, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT);
        auto image3D = createImage(VK_IMAGE_TYPE_3D, format, VK_SAMPLE_COUNT_1_BIT, usage, 1u, 0u);

        for (const auto& image : { image1D, image2D, image3D })
          context->initImage(image, VK_IMAGE_LAYOUT_UNDEFINED);

        typeViews[VK_IMAGE_VIEW_TYPE_1D] = createImageView(image1D, VK_IMAGE_VIEW_TYPE_1D, usage, 1u);
        typeViews[VK_IMAGE_VIEW_TYPE_1D_ARRAY] = createImageView(image1D, VK_IMAGE_VIEW_TYPE_1D_ARRAY, usage, 1u);
        typeViews[VK_IMAGE_VIEW_TYPE_2D] = createImageView(image2D, VK_IMAGE_VIEW_TYPE_2D, usage, 1u);
        typeViews[VK_IMAGE_VIEW_TYPE_2D_ARRAY] = createImageView(image2D, VK_IMAGE_VIEW_TYPE_2D_ARRAY, usage, 6u);
        typeViews[VK_IMAGE_VIEW_TYPE_CUBE] = createImageView(image2D, VK_IMAGE_VIEW_TYPE_CUBE, usage, 6u);
        typeViews[VK_IMAGE_VIEW_TYPE_3D] = createImageView(image3D, VK_IMAGE_VIEW_TYPE_3D, usage, 1u);

        if (m_device->features().core.features.imageCubeArray)
          typeViews[VK_IMAGE_VIEW_TYPE_CUBE_ARRAY] = createImageView(image2D, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY, usage, 6u);
      }

      // Four samples are only guaranteed for normalized formats
      DxvkFormatQuery query = { };
      query.format = multisampledFormats[i];
      query.type = VK_IMAGE_TYPE_2D;
      query.tiling = VK_IMAGE_TILING_OPTIMAL;
      query.usage = msUsage;

      auto limits = m_device->getFormatLimits(query);

      if (!limits || !(limits->sampleCounts & VK_SAMPLE_COUNT_4_BIT))
        query.format = multisampledFormats[0u];

      auto imageMS = createImage(VK_IMAGE_TYPE_2D, query.format, VK_SAMPLE_COUNT_4_BIT, msUsage, 1u, 0u);
      context->initImage(imageMS, VK_IMAGE_LAYOUT_UNDEFINED);
      views.multisampled = createImageView(imageMS, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_USAGE_SAMPLED_BIT, 1u);

      DxvkBufferViewKey bufferKey = { };
      bufferKey.offset = 0u;
      bufferKey.size = m_buffer->info().size;

      bufferKey.format = sampledFormats[i];
      bufferKey.usage = VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT;
      views.uniformTexel = m_buffer->createView(bufferKey);

      bufferKey.format = storageFormats[i];
      bufferKey.usage = VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT;
      views.storageTexel = m_buffer->createView(bufferKey);
    }

    // Created once, so wait for the clears instead of tracking them
    m_device->submitCommandList(context->endRecording(nullptr), 0u);
    m_device->waitForIdle();
  }


  Rc<DxvkImage> DxvkUnboundResources::createImage(
          VkImageType             type,
          VkFormat                format,
          VkSampleCountFlagBits   samples,
          VkImageUsageFlags       usage,
          uint32_t                layers,
          VkImageCreateFlags      flags) {
    DxvkImageCreateInfo info = { };
    info.type = type;
    info.format = format;
    info.flags = flags;
    info.sampleCount = samples;
    info.extent = { 1u, 1u, 1u };
    info.numLayers = layers;
    info.mipLevels = 1u;
    info.usage = usage | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.stages = m_device->getShaderPipelineStages() | VK_PIPELINE_STAGE_TRANSFER_BIT;
    info.access = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.layout = VK_IMAGE_LAYOUT_GENERAL;
    info.debugName = "Null image";

    return m_device->createImage(info, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  }


  Rc<DxvkImageView> DxvkUnboundResources::createImageView(
    const Rc<DxvkImage>&          image,
          VkImageViewType         type,
          VkImageUsageFlags       usage,
          uint32_t                layers) {
    DxvkImageViewKey key = { };
    key.viewType = type;
    key.usage = usage;
    key.format = image->info().format;
    key.aspects = VK_IMAGE_ASPECT_COLOR_BIT;
    key.mipIndex = 0u;
    key.mipCount = 1u;
    key.layerIndex = 0u;
    key.layerCount = layers;
    // The images are never transitioned out of the layout they were created in
    key.layout = image->info().layout;

    return image->createView(key);
  }


  uint32_t DxvkUnboundResources::getSampledTypeIndex(
    const DxvkShaderDescriptor&       binding) {
    if (binding.hasFlag(DxvkDescriptorFlag::SampledUint))
      return 1u;

    if (binding.hasFlag(DxvkDescriptorFlag::SampledSint))
      return 2u;

    return 0u;
  }


  Rc<DxvkSampler> DxvkUnboundResources::createSampler() {
    DxvkSamplerKey info;
    info.setFilter(VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR);
    info.setLodRange(-256.0f, 256.0f, 0.0f);
    info.setAddressModes(
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
    info.setReduction(VK_SAMPLER_REDUCTION_MODE_WEIGHTED_AVERAGE);

    return m_device->createSampler(info);
  }
  
  
  Rc<DxvkBuffer> DxvkUnboundResources::createBuffer() {
    DxvkBufferCreateInfo info;
    info.size       = MaxUniformBufferSize;
    info.usage      = VK_BUFFER_USAGE_TRANSFER_DST_BIT
                    | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT
                    | VK_BUFFER_USAGE_INDEX_BUFFER_BIT
                    | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT
                    | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
                    | VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT
                    | VK_BUFFER_USAGE_STORAGE_TEXEL_BUFFER_BIT;

    if (m_device->features().extTransformFeedback.transformFeedback)
      info.usage   |= VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT;

    info.stages     = VK_PIPELINE_STAGE_TRANSFER_BIT
                    | m_device->getShaderPipelineStages();
    info.access     = VK_ACCESS_UNIFORM_READ_BIT
                    | VK_ACCESS_SHADER_READ_BIT
                    | VK_ACCESS_SHADER_WRITE_BIT;
    info.debugName  = "Null buffer";
    
    Rc<DxvkBuffer> buffer = m_device->createBuffer(info,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
      VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

    std::memset(buffer->mapPtr(0), 0, info.size);
    return buffer;
  }
  
}
