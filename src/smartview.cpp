#include "smartview.hpp"
#include "fixed-dispatch.hpp"

#include "webview.impl.hpp"

#include "lease.hpp"
#include "scripts.hpp"

#include <atomic>
#include <functional>

#include <lockpp/lock.hpp>

extern "C" bool saucer_fixed_dispatch_default(
    const std::shared_ptr<void>&, const saucer::function_data&, saucer::fixed_executor&)
{
    return false;
}
#if defined(_MSC_VER)
extern "C" bool saucer_fixed_dispatch(
    const std::shared_ptr<void>&, const saucer::function_data&, saucer::fixed_executor&);
#pragma comment(linker, "/alternatename:saucer_fixed_dispatch=saucer_fixed_dispatch_default")
#else
extern "C" __attribute__((weak)) bool saucer_fixed_dispatch(
    const std::shared_ptr<void>& context, const saucer::function_data& message,
    saucer::fixed_executor& executor)
{
    return saucer_fixed_dispatch_default(context, message, executor);
}
#endif

extern "C" void saucer_fixed_parse_default(std::string_view, saucer::serializer_core::parse_result& result)
{
    result = std::monostate{};
}
#if defined(_MSC_VER)
extern "C" void saucer_fixed_parse(std::string_view, saucer::serializer_core::parse_result&);
#pragma comment(linker, "/alternatename:saucer_fixed_parse=saucer_fixed_parse_default")
#else
extern "C" __attribute__((weak)) void saucer_fixed_parse(std::string_view message, saucer::serializer_core::parse_result& result)
{
    saucer_fixed_parse_default(message, result);
}
#endif

namespace saucer
{
    void fixed_executor::resolve(std::string_view result) const
    {
        owner->resolve(id, result);
    }

    void fixed_executor::reject(std::string_view error) const
    {
        owner->reject(id, error);
    }

    using lockpp::lock;

    using resolver = serializer_core::resolver;
    using function = serializer_core::function;

    struct smartview_base::impl
    {
        using exposed = std::shared_ptr<function>;

      public:
        std::atomic_size_t id_counter{0};
        std::unique_ptr<serializer_core> serializer;

      public:
        lock<std::unordered_map<std::string, exposed>> functions;
        lock<std::unordered_map<std::size_t, resolver>> evaluations;
        lock<std::shared_ptr<void>> fixed_context;

      public:
        utils::lease<webview::impl *> lease;

      public:
        status on_message(std::string_view);

      public:
        void call(std::unique_ptr<function_data>);
        void resolve(std::unique_ptr<result_data>);
    };

    smartview_base::smartview_base(webview &&base, std::unique_ptr<serializer_core> serializer)
        : webview(std::move(base)), m_impl(std::make_shared<impl>())
    {
        using namespace scripts;

        m_impl->lease      = utils::lease{webview::m_impl.get()};
        m_impl->serializer = std::move(serializer);

        inject({
            .code      = m_impl->serializer->script(),
            .run_at    = script::time::creation,
            .clearable = false,
        });

        inject({
            .code      = std::format(bridge_script, m_impl->serializer->js_serializer()),
            .run_at    = script::time::creation,
            .clearable = false,
        });

        webview::m_impl->message_handler = m_impl;
    }

    void webview::impl::dispatch_message(std::string_view message)
    {
        if (on_message(message) == status::handled)
        {
            return;
        }
        if (auto handler = message_handler.lock(); handler && handler->on_message(message) == status::handled)
        {
            return;
        }
        events.get<event::message>().fire(message).find(status::handled);
    }

    smartview_base::smartview_base(smartview_base &&) noexcept = default;

    smartview_base::~smartview_base() = default;

    status smartview_base::impl::on_message(std::string_view message)
    {
        bool fixed;
        {
            auto context = fixed_context.read();
            fixed = static_cast<bool>(*context);
        }
        serializer_core::parse_result parsed{std::monostate{}};
        if (fixed)
        {
            saucer_fixed_parse(message, parsed);
        }
        else
        {
            parsed = serializer->parse(message);
        }

        overload visitor = {
            [fixed](std::monostate &)
            {
                // A malformed fixed message must not reach a mutable event callback.
                return fixed ? status::handled : status::unhandled;
            },
            [this](std::unique_ptr<function_data> &parsed)
            {
                call(std::move(parsed));
                return status::handled;
            },
            [this](std::unique_ptr<result_data> &parsed)
            {
                resolve(std::move(parsed));
                return status::handled;
            },
        };

        return std::visit(visitor, parsed);
    }

    void smartview_base::impl::call(std::unique_ptr<function_data> message)
    {
        fixed_executor direct{lease.value(), message->id};
        std::shared_ptr<void> context;
        {
            auto locked = fixed_context.read();
            context = *locked;
        }
        // A fixed endpoint bypasses the mutable map and std::move_only_function.
        if (saucer_fixed_dispatch(context, *message, direct))
        {
            return;
        }
        // Fixed endpoints never fall back to the mutable exposed-function map.
        if (context)
        {
            return direct.reject("\"Unknown fixed endpoint\"");
        }
        auto executor = serializer_core::executor{
            utils::defer(lease, [id = message->id](auto *self, auto result) { return self->resolve(id, result); }),
            utils::defer(lease, [id = message->id](auto *self, auto error) { return self->reject(id, error); }),
        };
        exposed function;

        if (auto locked = functions.write(); locked->contains(message->name))
        {
            function = locked->at(message->name);
        }
        else
        {
            return lease.value()->reject(message->id, std::format("\"No exposed function '{}'\"", message->name));
        }

        return (*function)(std::move(message), std::move(executor));
    }

    void smartview_base::set_fixed_dispatch_context(std::shared_ptr<void> context)
    {
        auto locked = m_impl->fixed_context.write();
        *locked = std::move(context);
    }

    void smartview_base::impl::resolve(std::unique_ptr<result_data> message)
    {
        resolver evaluation;

        if (auto locked = evaluations.write(); auto node = locked->extract(message->id))
        {
            evaluation = std::move(node.mapped());
        }
        else
        {
            return;
        }

        evaluation(std::move(message));
    }

    void smartview_base::add_function(std::string name, function &&resolve)
    {
        auto functions = m_impl->functions.write();
        functions->emplace(std::move(name), std::make_shared<function>(std::move(resolve)));
    }

    void smartview_base::add_evaluation(resolver &&resolve, std::string_view code)
    {
        auto id = m_impl->id_counter++;

        {
            auto locked = m_impl->evaluations.write();
            locked->emplace(id, std::move(resolve));
        }

        webview::execute(std::format("window.saucer.internal.resolve({}, async () => {})", id, code));
    }

    void smartview_base::unexpose()
    {
        auto locked = m_impl->functions.write();
        locked->clear();
    }

    void smartview_base::unexpose(const std::string &name)
    {
        auto locked = m_impl->functions.write();
        locked->erase(name);
    }
} // namespace saucer
