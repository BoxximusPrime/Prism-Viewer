#pragma once
#include <nvrhi/nvrhi.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace prism {
inline constexpr std::size_t upload_chunk_bytes=1024*1024;

// Growing whole-buffer writes leave an allocation for every old size in NVRHI's pool.
inline void write_buffer(nvrhi::ICommandList* commands,nvrhi::IBuffer* buffer,const void* data,
                         std::size_t bytes,std::uint64_t offset=0) {
    if(buffer->getDesc().isVolatile) {commands->writeBuffer(buffer,data,bytes,offset);return;}
    const auto* source=static_cast<const std::byte*>(data);
    for(std::size_t at=0;at<bytes;at+=upload_chunk_bytes)
        commands->writeBuffer(buffer,source+at,std::min(upload_chunk_bytes,bytes-at),offset+at);
}
inline nvrhi::CommandListHandle upload_commands(nvrhi::IDevice* device,nvrhi::CommandListParameters params={}) {
    return device->createCommandList(params.setUploadChunkSize(upload_chunk_bytes));
}
inline std::uint64_t upload_retention(std::uint64_t recent,std::uint64_t budget) {
    return std::max<std::uint64_t>(4*upload_chunk_bytes,std::min(budget,recent>UINT64_MAX/2 ? UINT64_MAX : recent*2));
}
}
