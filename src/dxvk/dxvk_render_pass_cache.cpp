#include "dxvk_device.h"
#include "dxvk_render_pass_cache.h"

namespace dxvk {

  DxvkRenderPassCache::DxvkRenderPassCache(DxvkDevice* device)
  : m_device(device),
    m_hasStoreOpNone(device->features().khrLoadStoreOpNone) {

  }


  DxvkRenderPassCache::~DxvkRenderPassCache() {
    auto vk = m_device->vkd();

    for (const auto& pass : m_passes)
      vk->vkDestroyRenderPass(vk->device(), pass.second, nullptr);
  }


  void DxvkRenderPassCache::registerView(
          VkImageView               view,
          VkFormat                  format,
          VkSampleCountFlagBits     samples) {
    std::lock_guard lock(m_viewMutex);
    m_views.insert_or_assign(view, ViewInfo { format, samples });
  }


  void DxvkRenderPassCache::unregisterView(
          VkImageView               view) {
    std::lock_guard lock(m_viewMutex);
    m_views.erase(view);
  }


  VkRenderPass DxvkRenderPassCache::getCompatibleRenderPass(
    const VkPipelineRenderingCreateInfo& info,
          VkSampleCountFlagBits     samples) {
    return getCompatibleRenderPass(info.colorAttachmentCount, info.pColorAttachmentFormats,
      info.depthAttachmentFormat, info.stencilAttachmentFormat, samples);
  }


  VkRenderPass DxvkRenderPassCache::getCompatibleRenderPass(
    const VkCommandBufferInheritanceRenderingInfo& info) {
    VkSampleCountFlagBits samples = info.rasterizationSamples
      ? info.rasterizationSamples : VK_SAMPLE_COUNT_1_BIT;

    return getCompatibleRenderPass(info.colorAttachmentCount, info.pColorAttachmentFormats,
      info.depthAttachmentFormat, info.stencilAttachmentFormat, samples);
  }


  DxvkRenderPassBegin DxvkRenderPassCache::beginRendering(
    const VkRenderingInfo&          info) {
    if (info.flags & ~VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT)
      throw DxvkError(str::format("Rendering flags 0x", std::hex, info.flags, " need dynamic rendering"));

    DxvkRenderPassKey key;
    key.colorCount = info.colorAttachmentCount;

    DxvkRenderPassBegin result;

    std::array<VkImageView, MaxRenderPassAttachments> views = { };
    uint32_t viewCount = 0u;

    // Attachment order matches createRenderPass
    for (uint32_t i = 0u; i < info.colorAttachmentCount; i++) {
      const auto& color = info.pColorAttachments[i];

      if (!color.imageView)
        continue;

      ViewInfo view = lookupView(color.imageView);

      auto& attachment = key.color[i];
      attachment.format = view.format;
      attachment.samples = view.samples;
      attachment.layout = color.imageLayout;
      attachment.loadOp = color.loadOp;
      attachment.storeOp = lowerStoreOp(color.storeOp);
      attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
      attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;

      result.clearValues[viewCount] = color.clearValue;
      views[viewCount++] = color.imageView;
    }

    for (uint32_t i = 0u; i < info.colorAttachmentCount; i++) {
      const auto& color = info.pColorAttachments[i];

      if (!color.imageView || !color.resolveImageView || !color.resolveMode)
        continue;

      // A render pass resolves color by average, or sample zero for integer formats
      ViewInfo view = lookupView(color.resolveImageView);

      auto& attachment = key.colorResolve[i];
      attachment.format = view.format;
      attachment.samples = view.samples;
      attachment.layout = color.resolveImageLayout;
      attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
      attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
      attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;

      views[viewCount++] = color.resolveImageView;
    }

    const VkRenderingAttachmentInfo* depth = info.pDepthAttachment && info.pDepthAttachment->imageView
      ? info.pDepthAttachment : nullptr;
    const VkRenderingAttachmentInfo* stencil = info.pStencilAttachment && info.pStencilAttachment->imageView
      ? info.pStencilAttachment : nullptr;

    if (depth && stencil && (depth->imageView != stencil->imageView || depth->imageLayout != stencil->imageLayout))
      throw DxvkError("Separate depth and stencil attachments need dynamic rendering");

    if (depth || stencil) {
      const auto& ds = depth ? *depth : *stencil;
      ViewInfo view = lookupView(ds.imageView);

      // An aspect the pass does not name keeps its contents
      VkAttachmentLoadOp keepLoadOp = m_hasStoreOpNone
        ? VK_ATTACHMENT_LOAD_OP_NONE : VK_ATTACHMENT_LOAD_OP_LOAD;
      VkAttachmentStoreOp keepStoreOp = lowerStoreOp(VK_ATTACHMENT_STORE_OP_NONE);

      auto& attachment = key.depthStencil;
      attachment.format = view.format;
      attachment.samples = view.samples;
      attachment.layout = ds.imageLayout;
      attachment.loadOp = depth ? depth->loadOp : keepLoadOp;
      attachment.storeOp = depth ? lowerStoreOp(depth->storeOp) : keepStoreOp;
      attachment.stencilLoadOp = stencil ? stencil->loadOp : keepLoadOp;
      attachment.stencilStoreOp = stencil ? lowerStoreOp(stencil->storeOp) : keepStoreOp;

      VkClearValue& clear = result.clearValues[viewCount];

      if (depth)
        clear.depthStencil.depth = depth->clearValue.depthStencil.depth;

      if (stencil)
        clear.depthStencil.stencil = stencil->clearValue.depthStencil.stencil;

      views[viewCount++] = ds.imageView;

      key.depthResolveMode = depth && depth->resolveImageView ? depth->resolveMode : VK_RESOLVE_MODE_NONE;
      key.stencilResolveMode = stencil && stencil->resolveImageView ? stencil->resolveMode : VK_RESOLVE_MODE_NONE;

      if (key.depthResolveMode || key.stencilResolveMode) {
        const auto& resolve = key.depthResolveMode ? *depth : *stencil;
        ViewInfo resolveView = lookupView(resolve.resolveImageView);

        auto& resolveAttachment = key.depthStencilResolve;
        resolveAttachment.format = resolveView.format;
        resolveAttachment.samples = resolveView.samples;
        resolveAttachment.layout = resolve.resolveImageLayout;
        resolveAttachment.loadOp = key.depthResolveMode ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : keepLoadOp;
        resolveAttachment.storeOp = key.depthResolveMode ? VK_ATTACHMENT_STORE_OP_STORE : keepStoreOp;
        resolveAttachment.stencilLoadOp = key.stencilResolveMode ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : keepLoadOp;
        resolveAttachment.stencilStoreOp = key.stencilResolveMode ? VK_ATTACHMENT_STORE_OP_STORE : keepStoreOp;

        views[viewCount++] = resolve.resolveImageView;
      }
    }

    result.renderPass = getRenderPass(key);
    result.clearValueCount = viewCount;
    result.contents = (info.flags & VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT)
      ? VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS
      : VK_SUBPASS_CONTENTS_INLINE;

    VkFramebufferCreateInfo fbInfo = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
    fbInfo.renderPass = result.renderPass;
    fbInfo.attachmentCount = viewCount;
    fbInfo.pAttachments = views.data();
    fbInfo.width = uint32_t(info.renderArea.offset.x) + info.renderArea.extent.width;
    fbInfo.height = uint32_t(info.renderArea.offset.y) + info.renderArea.extent.height;
    fbInfo.layers = info.layerCount;

    auto vk = m_device->vkd();

    VkResult vr = vk->vkCreateFramebuffer(vk->device(), &fbInfo, nullptr, &result.framebuffer);

    if (vr != VK_SUCCESS)
      throw DxvkError(str::format("Failed to create framebuffer: ", vr));

    return result;
  }


  VkRenderPass DxvkRenderPassCache::getRenderPass(
    const DxvkRenderPassKey&        key) {
    std::lock_guard lock(m_passMutex);

    auto entry = m_passes.find(key);

    if (entry != m_passes.end())
      return entry->second;

    VkRenderPass renderPass = createRenderPass(key);
    m_passes.insert({ key, renderPass });
    return renderPass;
  }


  VkRenderPass DxvkRenderPassCache::createRenderPass(
    const DxvkRenderPassKey&        key) const {
    std::array<VkAttachmentDescription2, MaxRenderPassAttachments> attachments = { };
    uint32_t attachmentCount = 0u;

    auto addAttachment = [&] (const DxvkRenderPassAttachment& attachment) {
      VkAttachmentReference2 ref = { VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2 };
      ref.attachment = VK_ATTACHMENT_UNUSED;

      if (!attachment.format)
        return ref;

      // Layouts stay as they are; barriers outside the pass do the transitions
      auto& desc = attachments[attachmentCount];
      desc = { VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2 };
      desc.format = attachment.format;
      desc.samples = attachment.samples;
      desc.loadOp = attachment.loadOp;
      desc.storeOp = attachment.storeOp;
      desc.stencilLoadOp = attachment.stencilLoadOp;
      desc.stencilStoreOp = attachment.stencilStoreOp;
      desc.initialLayout = attachment.layout;
      desc.finalLayout = attachment.layout;

      ref.attachment = attachmentCount++;
      ref.layout = attachment.layout;
      return ref;
    };

    std::array<VkAttachmentReference2, MaxNumRenderTargets> colorRefs = { };
    std::array<VkAttachmentReference2, MaxNumRenderTargets> resolveRefs = { };
    bool hasColorResolve = false;

    for (uint32_t i = 0u; i < key.colorCount; i++)
      colorRefs[i] = addAttachment(key.color[i]);

    for (uint32_t i = 0u; i < key.colorCount; i++) {
      resolveRefs[i] = addAttachment(key.colorResolve[i]);
      hasColorResolve |= resolveRefs[i].attachment != VK_ATTACHMENT_UNUSED;
    }

    VkAttachmentReference2 depthRef = addAttachment(key.depthStencil);
    VkAttachmentReference2 depthResolveRef = addAttachment(key.depthStencilResolve);

    VkSubpassDescriptionDepthStencilResolve depthResolve = { VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_DEPTH_STENCIL_RESOLVE };
    depthResolve.depthResolveMode = key.depthResolveMode;
    depthResolve.stencilResolveMode = key.stencilResolveMode;
    depthResolve.pDepthStencilResolveAttachment = &depthResolveRef;

    VkSubpassDescription2 subpass = { VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2 };
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = key.colorCount;
    subpass.pColorAttachments = key.colorCount ? colorRefs.data() : nullptr;
    subpass.pResolveAttachments = hasColorResolve ? resolveRefs.data() : nullptr;

    if (depthRef.attachment != VK_ATTACHMENT_UNUSED)
      subpass.pDepthStencilAttachment = &depthRef;

    if (depthResolveRef.attachment != VK_ATTACHMENT_UNUSED)
      subpass.pNext = &depthResolve;

    VkRenderPassCreateInfo2 info = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2 };
    info.attachmentCount = attachmentCount;
    info.pAttachments = attachments.data();
    info.subpassCount = 1u;
    info.pSubpasses = &subpass;

    auto vk = m_device->vkd();

    VkRenderPass renderPass = VK_NULL_HANDLE;
    VkResult vr = vk->vkCreateRenderPass2(vk->device(), &info, nullptr, &renderPass);

    if (vr != VK_SUCCESS)
      throw DxvkError(str::format("Failed to create render pass: ", vr));

    return renderPass;
  }


  DxvkRenderPassCache::ViewInfo DxvkRenderPassCache::lookupView(
          VkImageView               view) {
    std::lock_guard lock(m_viewMutex);

    auto entry = m_views.find(view);

    if (entry == m_views.end())
      throw DxvkError("Attachment view not registered with the render pass cache");

    return entry->second;
  }


  VkRenderPass DxvkRenderPassCache::getCompatibleRenderPass(
          uint32_t                  colorCount,
    const VkFormat*                 colorFormats,
          VkFormat                  depthFormat,
          VkFormat                  stencilFormat,
          VkSampleCountFlagBits     samples) {
    // Compatibility only looks at formats and sample counts
    DxvkRenderPassKey key;
    key.colorCount = colorCount;

    auto setAttachment = [&] (DxvkRenderPassAttachment& attachment, VkFormat format) {
      attachment.format = format;
      attachment.samples = samples;
      attachment.layout = VK_IMAGE_LAYOUT_GENERAL;
      attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
      attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
      attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
    };

    for (uint32_t i = 0u; i < colorCount; i++) {
      if (colorFormats[i])
        setAttachment(key.color[i], colorFormats[i]);
    }

    VkFormat depthStencilFormat = depthFormat ? depthFormat : stencilFormat;

    if (depthStencilFormat)
      setAttachment(key.depthStencil, depthStencilFormat);

    return getRenderPass(key);
  }


  VkAttachmentStoreOp DxvkRenderPassCache::lowerStoreOp(
          VkAttachmentStoreOp       op) const {
    // Without the extension, keeping contents means storing them
    if (op == VK_ATTACHMENT_STORE_OP_NONE && !m_hasStoreOpNone)
      return VK_ATTACHMENT_STORE_OP_STORE;

    return op;
  }

}
