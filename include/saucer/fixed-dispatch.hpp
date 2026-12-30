#pragma once

#include "webview.hpp"
#include <string_view>

namespace saucer
{
    class fixed_executor final
    {
        webview::impl* owner;
        std::size_t id;

    public:
        fixed_executor(webview::impl* value, std::size_t request) : owner(value), id(request) {}
        fixed_executor(const fixed_executor&) = delete;
        fixed_executor& operator=(const fixed_executor&) = delete;

        void resolve(std::string_view result) const;
        void reject(std::string_view error) const;
    };
}
