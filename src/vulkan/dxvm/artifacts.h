#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <vulkan/vulkan_core.h>

void RecordBCnArtifacts(
    struct dxvm_device* device, struct dxvm_image* wimg,
    const VkBufferImageCopy* region, VkBuffer srcBuffer,
    VkBuffer stagingBuffer, int decode_id, bool validate_bcn);

void RecordBCnSrcArtifacts(
    struct dxvm_device* device, VkFormat original_format,
    const VkBufferImageCopy* region, VkBuffer srcBuffer,
    int decode_id);

void dxvm_dump_artifact(const char* name, const void* data, size_t size);

#ifdef __cplusplus
}
#endif