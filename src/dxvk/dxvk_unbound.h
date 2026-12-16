#pragma once

#include <mutex>

#include "dxvk_buffer.h"
#include "dxvk_image.h"
#include "dxvk_pipelayout.h"
#include "dxvk_sampler.h"

namespace dxvk {

  class DxvkContext;
  
  /**
   * \brief Unbound resources
   * 
   * Creates dummy resources that will be used
   * for descriptor sets when the client API did
   * not bind a compatible resource to a slot.
   */
  class DxvkUnboundResources {
    
  public:
    
    DxvkUnboundResources(DxvkDevice* dev);
    ~DxvkUnboundResources();
    
    /**
     * \brief Dummy buffer handle
     * 
     * Returns a handle to a buffer filled with zeroes.
     * Use for unbound transform feedback buffers only.
     * \returns Dummy buffer handle
     */
    DxvkResourceBufferInfo bufferInfo();

    /**
     * \brief Dummy sampler object
     * 
     * Points to a sampler which was created with
     * reasonable default values. Client APIs may
     * still require different behaviour.
     * \returns Dummy sampler
     */
    DxvkSamplerDescriptor samplerInfo();

    /**
     * \brief Legacy descriptor for an unbound resource
     *
     * Null handles where the device has null descriptors. Otherwise
     * views of zeroed resources that match the binding's view type
     * and sampled type, so that reads return zero.
     * \param [in] binding Shader binding
     * \returns Descriptor to write for the binding
     */
    DxvkLegacyDescriptor legacyDescriptor(
      const DxvkShaderDescriptor&       binding);

    /**
     * \brief Descriptor for an unbound float sampled image
     *
     * \param [in] viewType Image view type
     * \returns \c nullptr where the device has null descriptors,
     *    otherwise a view of a zeroed image of that type
     */
    const DxvkDescriptor* sampledImageDescriptor(
            VkImageViewType           viewType);

  private:

    /// Sampled types: float, unsigned and signed integer
    static constexpr uint32_t SampledTypeCount = 3u;

    struct ImageViews {
      std::array<Rc<DxvkImageView>, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY + 1u> sampled;
      std::array<Rc<DxvkImageView>, VK_IMAGE_VIEW_TYPE_CUBE_ARRAY + 1u> storage;
      Rc<DxvkImageView> multisampled;
      Rc<DxvkBufferView> uniformTexel;
      Rc<DxvkBufferView> storageTexel;
    };

    bool                    m_hasNullDescriptor;
    std::atomic<bool>       m_viewsCreated = { false };
    std::array<ImageViews, SampledTypeCount> m_views;

    void ensureViews();

    void createViews();

    Rc<DxvkImage> createImage(
            VkImageType             type,
            VkFormat                format,
            VkSampleCountFlagBits   samples,
            VkImageUsageFlags       usage,
            uint32_t                layers,
            VkImageCreateFlags      flags);

    Rc<DxvkImageView> createImageView(
      const Rc<DxvkImage>&          image,
            VkImageViewType         type,
            VkImageUsageFlags       usage,
            uint32_t                layers);

    static uint32_t getSampledTypeIndex(
      const DxvkShaderDescriptor&       binding);

    
    DxvkDevice*             m_device;

    std::atomic<bool>       m_bufferCreated = { false };
    std::atomic<bool>       m_samplerCreated = { false };

    dxvk::mutex             m_mutex;
    Rc<DxvkSampler>         m_sampler;
    Rc<DxvkBuffer>          m_buffer;
    
    Rc<DxvkSampler> createSampler();
    
    Rc<DxvkBuffer> createBuffer();
    
  };
  
}
