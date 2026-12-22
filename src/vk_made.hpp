// SPDX-License-Identifier: LGPL-2.1-only WITH AdditionRef-Terni-linking-exception
// Copyright (C) 2026 Rafał Zając
#pragma once
// VK_CHECK(made(vkCreateX(..., &handle), handle)): a Vulkan call that fails leaves its results
// undefined, so set the handle to null then, which every destroy call accepts.

#include <vulkan/vulkan.h>

namespace terni::detail {

template <class T>
VkResult made(VkResult result, T& handle) {
    if (result != VK_SUCCESS) handle = {};
    return result;
}

}  // namespace terni::detail
