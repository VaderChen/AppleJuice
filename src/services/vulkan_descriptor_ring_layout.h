#pragma once
// vkUpdateDescriptorSets 的客體錄製佇列：客體常式（guest_thread_x64.s）與宿主（vulkan_descriptor_ring.hpp）共用的版面。
// 每條執行緒一個佇列，位址放在 TEB 私有頁；尾端與紀錄只由該執行緒寫入，其餘欄位只由宿主寫入。
#define X64ARM_VULKAN_RING_X64_OFFSET 0x49c0
#define X64ARM_VULKAN_RING_TAIL       0
#define X64ARM_VULKAN_RING_HEAD       128
#define X64ARM_VULKAN_RING_CURRENT    136
#define X64ARM_VULKAN_RING_RECORDS    256
#define X64ARM_VULKAN_RING_CAPACITY   256
// 紀錄（48 位元組）：描述元集、binding、陣列元素（與 VkWriteDescriptorSet 位移 16 起的 16 位元組相同）、類型、一筆資訊結構。
#define X64ARM_VULKAN_RECORD_TYPE     16
#define X64ARM_VULKAN_RECORD_INFO     24
#define X64ARM_VULKAN_RECORD_SIZE     48
