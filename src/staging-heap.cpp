#include "staging-heap.h"

#include "rhi-shared.h"
#include "device.h"

#include <algorithm>

namespace rhi {

void StagingHeap::initialize(Device* device, Size pageSize, MemoryType memoryType, Size retainSize)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_device = device;
    // A page must hold at least one allocation granule (this also avoids dividing by a zero page size).
    m_pageSize = std::max<Size>(alignAllocationSize(pageSize), m_allocationGranularity);
    m_memoryType = memoryType;
    m_retainSize = retainSize;

    // Can safely keep pages mapped for all platforms other than WebGPU and Metal.
    // On WebGPU, mapped buffers cannot be used during dispatches.
    // On Metal, this is required to add synchronization between CPU/GPU resource.
    // If this gets any more complex, should init staging heap separately per device
    // with correct configs, but for a single bool that seems overkill.
    m_keepPagesMapped =
        !(device->getInfo().deviceType == DeviceType::WGPU || device->getInfo().deviceType == DeviceType::Metal);
}

void StagingHeap::releaseAllFreePages()
{
    std::vector<Page*> pagesToRemove;
    for (auto& page : m_pages)
    {
        if (page.second->getUsed() == 0)
            pagesToRemove.push_back(page.second.get());
    }
    for (auto page : pagesToRemove)
        freePage(page);
}

void StagingHeap::release()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    releaseAllFreePages();
    SLANG_RHI_ASSERT(m_totalUsed == 0);
    SLANG_RHI_ASSERT(m_pages.size() == 0);
    m_pages.clear();
}

Result StagingHeap::allocHandle(size_t size, MetaData metadata, StagingHeap::Handle** outHandle)
{
    return allocHandle(size, m_defaultAlignment, metadata, outHandle);
}

Result StagingHeap::allocHandle(size_t size, Size alignment, MetaData metadata, StagingHeap::Handle** outHandle)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return allocHandleInternal(size, alignment, metadata, outHandle);
}

Result StagingHeap::alloc(size_t size, MetaData metadata, StagingHeap::Allocation* outAllocation)
{
    return alloc(size, m_defaultAlignment, metadata, outAllocation);
}

Result StagingHeap::alloc(size_t size, Size alignment, MetaData metadata, StagingHeap::Allocation* outAllocation)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return allocInternal(size, alignment, metadata, outAllocation);
}

Result StagingHeap::allocHandleInternal(size_t size, Size alignment, MetaData metadata, StagingHeap::Handle** outHandle)
{
    *outHandle = nullptr;
    Allocation allocation;
    SLANG_RETURN_ON_FAIL(allocInternal(size, alignment, metadata, &allocation));

    RefPtr<Handle> res = new Handle(this, allocation);
    returnRefPtr(outHandle, res);
    return SLANG_OK;
}

Result StagingHeap::allocInternal(
    size_t size,
    Size alignment,
    MetaData metadata,
    StagingHeap::Allocation* outAllocation
)
{
    if (alignment == 0)
        return SLANG_E_INVALID_ARG;

    // Get aligned size.
    size_t alignedSize = alignAllocationSize(size);

    // If pages are kept mapped, then can't have multiple threads allocating from the same page,
    // so record the thread id to lock pages to.
    auto thread_id = m_keepPagesMapped ? std::thread::id() : std::this_thread::get_id();

    // Allocations that fit in a page are sub-allocated from standard pages only.
    // Larger allocations are served from (retained) oversized pages only. Keeping the two
    // apart avoids small allocations fragmenting the large pages kept around for reuse.
    bool isLarge = alignedSize > m_pageSize;

    // Attempt to allocate from an existing page.
    for (auto& page_pair : m_pages)
    {
        Page* page = page_pair.second;
        bool isStandardPage = page->getCapacity() == m_pageSize;
        if (isLarge == isStandardPage)
            continue;
        if (page->getCapacity() - page->getUsed() < alignedSize)
            continue;
        if (page->getLockedToThread() == std::thread::id() || page->getLockedToThread() == thread_id)
        {
            std::list<Node>::iterator node;
            if (page->allocNode(alignedSize, alignment, metadata, thread_id, node))
            {
                Allocation res;
                res.page = page;
                res.node = node;
                m_totalUsed += alignedSize;
                *outAllocation = res;
                return SLANG_OK;
            }
        }
    }

    // Can't fit in existing page, so allocate from new one.
    // Oversized pages are rounded up to a multiple of the page size to improve reuse.
    size_t pageSize = isLarge ? (alignedSize + m_pageSize - 1) / m_pageSize * m_pageSize : m_pageSize;
    Page* page;
    SLANG_RETURN_ON_FAIL(allocPage(pageSize, &page));
    std::list<Node>::iterator node;
    page->allocNode(alignedSize, alignment, metadata, thread_id, node);

    Allocation res;
    res.page = page;
    res.node = node;
    m_totalUsed += alignedSize;

    *outAllocation = res;
    return SLANG_OK;
}

Result StagingHeap::stageHandle(const void* data, size_t size, MetaData metadata, Handle** outHandle)
{
    return stageHandle(data, size, m_defaultAlignment, metadata, outHandle);
}

Result StagingHeap::stageHandle(const void* data, size_t size, Size alignment, MetaData metadata, Handle** outHandle)
{
    // Perform thread safe allocation.
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        SLANG_RETURN_ON_FAIL(allocHandleInternal(size, alignment, metadata, outHandle));
    }

    // Copy data to page.
    return write((*outHandle)->getAllocation(), data, size);
}

Result StagingHeap::stage(const void* data, size_t size, MetaData metadata, Allocation* outAllocation)
{
    return stage(data, size, m_defaultAlignment, metadata, outAllocation);
}

Result StagingHeap::stage(const void* data, size_t size, Size alignment, MetaData metadata, Allocation* outAllocation)
{
    // Perform thread safe allocation.
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        SLANG_RETURN_ON_FAIL(allocInternal(size, alignment, metadata, outAllocation));
    }

    // Copy data to page.
    return write(*outAllocation, data, size);
}

Result StagingHeap::map(const Allocation& allocation, void** outAddress)
{
    Page* page = allocation.getPage();
    Offset offset = allocation.getOffset();
    if (!m_keepPagesMapped)
        SLANG_RETURN_ON_FAIL(page->map(m_device, offset, allocation.getSize()));
    *outAddress = page->getMapped(offset);
    return SLANG_OK;
}

Result StagingHeap::unmap(const Allocation& allocation)
{
    if (!m_keepPagesMapped)
        return allocation.getPage()->unmap(m_device);
    else
        return SLANG_OK;
}

Result StagingHeap::write(const Allocation& allocation, const void* data, size_t size)
{
    Page* page = allocation.getPage();
    if (m_keepPagesMapped)
    {
        memcpy(page->getMapped(allocation.getOffset()), data, size);
        return SLANG_OK;
    }
    return m_device->writeUploadBuffer(page->getBuffer(), allocation.getOffset(), size, data);
}

void StagingHeap::free(Allocation allocation)
{
    std::lock_guard<std::mutex> lock(m_mutex);

    // Decrement overall total used (before freeing node).
    m_totalUsed -= allocation.node->size;

    // Free the node from the page.
    RefPtr<Page> page = m_pages[allocation.getPageId()];
    page->freeNode(allocation.node);

    // If the page is now empty, keep it around for reuse, but release least recently
    // used empty pages if the total empty capacity exceeds the retain budget.
    if (page->getUsed() == 0)
    {
        page->setLastFreedTick(++m_freeTick);
        trimFreePages();
    }
}

void StagingHeap::trimFreePages()
{
    std::vector<Page*> emptyPages;
    Size emptyCapacity = 0;
    for (auto& p : m_pages)
    {
        if (p.second->getUsed() == 0)
        {
            emptyPages.push_back(p.second.get());
            emptyCapacity += p.second->getCapacity();
        }
    }
    if (emptyCapacity <= m_retainSize)
        return;

    std::sort(
        emptyPages.begin(),
        emptyPages.end(),
        [](const Page* a, const Page* b)
        {
            return a->getLastFreedTick() < b->getLastFreedTick();
        }
    );
    for (Page* page : emptyPages)
    {
        if (emptyCapacity <= m_retainSize)
            break;
        emptyCapacity -= page->getCapacity();
        freePage(page);
    }
}

Result StagingHeap::allocPage(size_t size, StagingHeap::Page** outPage)
{
    *outPage = nullptr;

    ComPtr<IBuffer> bufferPtr;
    BufferDesc bufferDesc;
    bufferDesc.usage = BufferUsage::CopyDestination | BufferUsage::CopySource;
    bufferDesc.defaultState = ResourceState::General;
    bufferDesc.memoryType = m_memoryType;
    bufferDesc.size = size;

    // Attempt to create buffer.
    SLANG_RETURN_ON_FAIL(m_device->createBuffer(bufferDesc, nullptr, bufferPtr.writeRef()));

    // Create page and store buffer pointer.
    RefPtr<Page> page = new Page(m_nextPageId++, checked_cast<Buffer*>(bufferPtr.get()));

    // If always mapped, map page now. Only add the page to the heap once mapping succeeded,
    // so a failed map cannot leave an unmapped page behind for later allocations.
    if (m_keepPagesMapped)
        SLANG_RETURN_ON_FAIL(page->map(m_device, 0, page->getCapacity()));

    m_pages.insert({page->getId(), page});
    m_totalCapacity += size;

    *outPage = page.get();
    return SLANG_OK;
}

void StagingHeap::freePage(StagingHeap::Page* page)
{
    SLANG_RHI_ASSERT(page->getUsed() == 0);
    m_totalCapacity -= page->getCapacity();

    // If always mapped, unmap page now
    if (m_keepPagesMapped)
        page->unmap(m_device);

    m_pages.erase(page->getId());
}

void StagingHeap::checkConsistency()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    size_t totalUsed = 0;
    for (auto& page : m_pages)
    {
        page.second->checkConsistency();
        totalUsed += page.second->getUsed();
    }
    SLANG_RHI_ASSERT(totalUsed == m_totalUsed);
}

StagingHeap::Page::Page(int id, RefPtr<Buffer> buffer)
    : m_id(id)
    , m_buffer(buffer)
{
    m_totalCapacity = buffer->getDesc().size;
    m_totalUsed = 0;
    m_nodes.push_back({0, m_totalCapacity, true, {}});
};

bool StagingHeap::Page::allocNode(
    Size size,
    Size alignment,
    StagingHeap::MetaData metadta,
    std::thread::id lock_to_thread,
    std::list<Node>::iterator& res
)
{
    // Check if page is locked to a thread, and if so, that it is the same thread.
    SLANG_RHI_ASSERT(m_locked_to_thread == lock_to_thread || m_locked_to_thread == std::thread::id());

    // Scan nodes for a free slot that can hold the requested aligned range.
    for (auto node = m_nodes.begin(); node != m_nodes.end(); ++node)
    {
        if (!node->free)
            continue;

        const Size alignedOffset = math::calcAligned(node->offset, alignment);
        const Size padding = alignedOffset - node->offset;
        if (padding > node->size || node->size - padding < size)
            continue;

        // Preserve any free prefix needed to align the allocation.
        if (padding > 0)
        {
            const Size remainingSize = node->size - padding;
            auto next = std::next(node);
            node = m_nodes.insert(next, {alignedOffset, remainingSize, true, {}});
            std::prev(node)->size = padding;
        }

        // Got one. Increment total used in page.
        m_totalUsed += size;

        // If node is bigger than necessary, split it.
        if (node->size > size)
        {
            auto next = std::next(node);
            m_nodes.insert(next, {node->offset + size, node->size - size, true, {}});
            node->size = size;
        }

        // Mark node as not free, and store meta data.
        node->free = false;
        node->metadata = metadta;

        // Lock to the thread (if specified)
        m_locked_to_thread = lock_to_thread;

        // Return iterator to node.
        res = node;
        return true;
    }

    // No free node found.
    res = m_nodes.end();
    return false;
}

void StagingHeap::Page::freeNode(std::list<StagingHeap::Node>::iterator node)
{
    SLANG_RHI_ASSERT(!node->free);

    // Decrement total used in page.
    m_totalUsed -= node->size;

    // Merge with previous node if it exists and is free.
    if (node != m_nodes.begin())
    {
        auto prev = std::prev(node);
        if (prev->free)
        {
            prev->size += node->size;
            m_nodes.erase(node);
            node = prev;
        }
    }

    // Merge with next node if it exists and is free.
    auto next = std::next(node);
    if (next != m_nodes.end())
    {
        if (next->free)
        {
            node->size += next->size;
            m_nodes.erase(next);
        }
    }

    // Mark node as free.
    node->free = true;

    // Unlock thread if back to 0 allocs
    if (m_totalUsed == 0)
        m_locked_to_thread = std::thread::id();
}

void StagingHeap::Page::checkConsistency()
{
    size_t totalUsed = 0;
    size_t offset = 0;
    bool prevFree = false;
    for (const StagingHeap::Node& node : m_nodes)
    {
        // Check node offset matches the tracked offset.
        SLANG_RHI_ASSERT(node.offset == offset);

        // Track total allocated.
        if (!node.free)
        {
            totalUsed += node.size;
        }

        // Check for free node following a free node.
        if (offset != 0 && node.free)
        {
            SLANG_RHI_ASSERT(!prevFree);
        }

        // Track offset + free state.
        offset += node.size;
        prevFree = node.free;
    }

    // Check total used matches tracked total used.
    SLANG_RHI_ASSERT(totalUsed == m_totalUsed);

    // Check total capacity matches tracked total capacity.
    SLANG_RHI_ASSERT(offset == m_totalCapacity);
}

Result StagingHeap::Page::map(Device* device, Offset offset, Size size)
{
    SLANG_RHI_ASSERT(!m_mapped);
    SLANG_RHI_ASSERT(offset <= m_totalCapacity);
    SLANG_RHI_ASSERT(size <= m_totalCapacity - offset);
    SLANG_RETURN_ON_FAIL(device->mapBufferRange(
        m_buffer,
        m_buffer->m_desc.memoryType == MemoryType::Upload ? CpuAccessMode::Write : CpuAccessMode::Read,
        offset,
        size,
        &m_mapped
    ));
    m_mappedOffset = offset;
    m_mappedSize = size;
    return SLANG_OK;
}

Result StagingHeap::Page::unmap(Device* device)
{
    SLANG_RHI_ASSERT(m_mapped);
    SLANG_RETURN_ON_FAIL(device->unmapBuffer(m_buffer));
    m_mapped = nullptr;
    m_mappedOffset = 0;
    m_mappedSize = 0;
    return SLANG_OK;
}

} // namespace rhi
