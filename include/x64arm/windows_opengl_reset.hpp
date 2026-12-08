#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <utility>

namespace x64arm {

inline constexpr unsigned gl_no_reset_notification=0x8261;
inline constexpr unsigned gl_lose_context_on_reset=0x8252;
inline constexpr unsigned gl_context_lost=0x0507;

enum class OpenGlResetCause : std::uint32_t {None=0,Guilty=0x8253,Innocent=0x8254,Unknown=0x8255};
struct OpenGlResetSignal {};

class OpenGlResetState {
    struct Group {
        std::atomic<std::uint64_t> event{};
        std::atomic<std::uint32_t> next_context{2};
    };
public:
    // Metal 完成回呼只保留共享狀態及來源代號，context 已銷毀時也可通知同群組的成員。
    struct Reporter {
        std::shared_ptr<Group> group;
        std::uint32_t context{};
        explicit operator bool()const noexcept{return static_cast<bool>(group);}
        void publish(OpenGlResetCause cause)const noexcept{
            if(!group || cause==OpenGlResetCause::None)return;
            std::uint64_t empty=0;
            const auto event=(std::uint64_t{context}<<32)|static_cast<std::uint32_t>(cause);
            group->event.compare_exchange_strong(empty,event,std::memory_order_release,std::memory_order_relaxed);
        }
    };

    class GuestCall {
    public:
        explicit GuestCall(OpenGlResetState* state):state_(state),previous_(state && std::exchange(state->abort_guest_call_,true)){}
        ~GuestCall(){if(state_)state_->abort_guest_call_=previous_;}
        GuestCall(const GuestCall&)=delete;
        GuestCall& operator=(const GuestCall&)=delete;
    private:
        OpenGlResetState* state_;
        bool previous_;
    };

    void enable(){reporter_={std::make_shared<Group>(),1};}
    unsigned strategy()const noexcept{return reporter_?gl_lose_context_on_reset:gl_no_reset_notification;}
    Reporter reporter()const noexcept{return reporter_;}
    bool lost()const noexcept{return event()!=0;}
    void join(const OpenGlResetState& source)noexcept{
        if(!source.reporter_ || reporter_.group==source.reporter_.group)return;
        const auto& group=source.reporter_.group;
        reporter_={group,group->next_context.fetch_add(1,std::memory_order_relaxed)};
    }
    OpenGlResetCause take_status()noexcept{
        const auto value=event();
        if(!value || std::exchange(reported_,true))return OpenGlResetCause::None;
        const auto cause=static_cast<OpenGlResetCause>(static_cast<std::uint32_t>(value));
        const auto origin=static_cast<std::uint32_t>(value>>32);
        return cause==OpenGlResetCause::Guilty && origin!=reporter_.context?OpenGlResetCause::Innocent:cause;
    }
    unsigned take_error()noexcept{
        if(!lost())return 0;
        const bool first=!std::exchange(loss_error_reported_,true);
        const bool pending=std::exchange(rejected_,false);
        return first || pending?gl_context_lost:0;
    }
    void reject()noexcept{rejected_=true;}
    void abort_guest_call_if_lost()const{
        if(abort_guest_call_ && lost())throw OpenGlResetSignal{};
    }

private:
    std::uint64_t event()const noexcept{
        return reporter_?reporter_.group->event.load(std::memory_order_acquire):0;
    }
    Reporter reporter_;
    bool reported_{},loss_error_reported_{},rejected_{},abort_guest_call_{};
};

}
