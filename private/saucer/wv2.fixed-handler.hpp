#pragma once

#include "webview.impl.hpp"
#include <wrl.h>
#include <WebView2.h>

namespace saucer
{
    // The callback target is a template argument, never a writable object member.
    // WebView2 owns the COM reference; the owner invalidates it before closing.
    template <typename Interface, typename Args, auto Method>
    class FixedWebViewHandler final : public Microsoft::WRL::RuntimeClass<
        Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, Interface>
    {
        webview::impl* owner;

    public:
        explicit FixedWebViewHandler(webview::impl* value) : owner(value) {}

        void invalidate() { owner = nullptr; }

        HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2* sender, Args* args) override
        {
            return owner ? Method(owner, sender, args) : S_OK;
        }
    };
}
