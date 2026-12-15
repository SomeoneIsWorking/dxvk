#pragma once

#include <array>
#include <cstring>
#include <unordered_map>

#include "dxvk_hash.h"
#include "dxvk_include.h"
#include "dxvk_limits.h"

#include "../util/thread.h"

namespace dxvk {

  class DxvkDevice;

  /// Color attachments and their resolves, depth-stencil and its resolve
  constexpr uint32_t MaxRenderPassAttachments = 2u * MaxNumRenderTargets + 2u;

  /**
   * \brief Render pass attachment
   *
   * An unused attachment has an undefined format.
   */
  struct DxvkRenderPassAttachment {
    VkFormat              format;
    VkSampleCountFlagBits samples;
    VkImageLayout         layout;
    VkAttachmentLoadOp    loadOp;
    VkAttachmentStoreOp   storeOp;
    VkAttachmentLoadOp    stencilLoadOp;
    VkAttachmentStoreOp   stencilStoreOp;
  };


  /**
   * \brief Render pass key
   *
   * Describes a single-subpass render pass. Zero-initialized
   * so that it can be hashed and compared as raw memory.
   */
  struct DxvkRenderPassKey {
    std::array<DxvkRenderPassAttachment, MaxNumRenderTargets> color;
    std::array<DxvkRenderPassAttachment, MaxNumRenderTargets> colorResolve;
    DxvkRenderPassAttachment depthStencil;
    DxvkRenderPassAttachment depthStencilResolve;
    VkResolveModeFlagBits depthResolveMode;
    VkResolveModeFlagBits stencilResolveMode;
    uint32_t colorCount;

    DxvkRenderPassKey() {
      std::memset(this, 0, sizeof(*this));
    }

    bool eq(const DxvkRenderPassKey& other) const {
      return !std::memcmp(this, &other, sizeof(*this));
    }

    size_t hash() const {
      DxvkHashState hash;
      auto words = reinterpret_cast<const uint32_t*>(this);

      for (size_t i = 0u; i < sizeof(*this) / sizeof(uint32_t); i++)
        hash.add(words[i]);

      return hash;
    }
  };


  /**
   * \brief Render pass begin info
   *
   * A pass begun with this owns its framebuffer,
   * which the command list destroys once it is done.
   */
  struct DxvkRenderPassBegin {
    VkRenderPass  renderPass  = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkSubpassContents contents = VK_SUBPASS_CONTENTS_INLINE;
    uint32_t      clearValueCount = 0u;
    std::array<VkClearValue, MaxRenderPassAttachments> clearValues = { };
  };


  /**
   * \brief Render pass objects for devices without dynamic rendering
   *
   * Turns dynamic rendering info into render pass and framebuffer
   * objects. Rendering info carries only view handles, so attachment
   * views are registered with their format and sample count.
   */
  class DxvkRenderPassCache {

  public:

    explicit DxvkRenderPassCache(DxvkDevice* device);

    ~DxvkRenderPassCache();

    DxvkRenderPassCache             (const DxvkRenderPassCache&) = delete;
    DxvkRenderPassCache& operator = (const DxvkRenderPassCache&) = delete;

    /**
     * \brief Registers an attachment view
     */
    void registerView(
            VkImageView               view,
            VkFormat                  format,
            VkSampleCountFlagBits     samples);

    /**
     * \brief Unregisters an attachment view before it is destroyed
     */
    void unregisterView(
            VkImageView               view);

    /**
     * \brief Render pass compatible with a pipeline's attachments
     */
    VkRenderPass getCompatibleRenderPass(
      const VkPipelineRenderingCreateInfo& info,
            VkSampleCountFlagBits     samples);

    /**
     * \brief Render pass compatible with an inherited pass
     */
    VkRenderPass getCompatibleRenderPass(
      const VkCommandBufferInheritanceRenderingInfo& info);

    /**
     * \brief Creates the objects to begin a pass with
     *
     * The returned framebuffer is owned by the caller.
     */
    DxvkRenderPassBegin beginRendering(
      const VkRenderingInfo&          info);

  private:

    struct ViewInfo {
      VkFormat              format;
      VkSampleCountFlagBits samples;
    };

    DxvkDevice*   m_device;
    bool          m_hasStoreOpNone;

    dxvk::mutex   m_viewMutex;
    std::unordered_map<VkImageView, ViewInfo> m_views;

    dxvk::mutex   m_passMutex;
    std::unordered_map<DxvkRenderPassKey, VkRenderPass, DxvkHash, DxvkEq> m_passes;

    VkRenderPass getRenderPass(
      const DxvkRenderPassKey&        key);

    VkRenderPass createRenderPass(
      const DxvkRenderPassKey&        key) const;

    ViewInfo lookupView(
            VkImageView               view);

    VkRenderPass getCompatibleRenderPass(
            uint32_t                  colorCount,
      const VkFormat*                 colorFormats,
            VkFormat                  depthFormat,
            VkFormat                  stencilFormat,
            VkSampleCountFlagBits     samples);

    VkAttachmentStoreOp lowerStoreOp(
            VkAttachmentStoreOp       op) const;

  };

}
