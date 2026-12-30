#pragma once

#include "webview.impl.hpp"
#include "lease.hpp"

namespace saucer
{
    struct WebViewMessage
    {
        utils::rental<webview::impl*> owner;
        std::string text;

        void dispatch()
        {
            auto locked = owner.access();
            if (auto value = locked.value())
            {
                (*value)->dispatch_message(text);
            }
        }
    };
}
