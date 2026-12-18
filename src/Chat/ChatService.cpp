#include "Chat/ChatService.hpp"
#include "Net/HttpClient.hpp"
#include "Config.hpp"
#include "logging.hpp"

#include <algorithm>
#include <exception>
#include <memory>

namespace StandaloneStreamChat::Chat {
    ChatService::ChatService(MessageHandler onMessage, StatusHandler onStatus)
        : _onMessage(std::move(onMessage)), _onStatus(std::move(onStatus)) {}

    ChatService::~ChatService() { Stop(); }

    void ChatService::Start() {
        if (_thread.joinable())
            return;
        _stopping = false;
        _thread = std::thread(&ChatService::Run, this);
        _viewerThread = std::thread(&ChatService::RunViewers, this);
    }

    void ChatService::RequestStop() { _stopping = true; }

    void ChatService::Report(StatusKind kind, std::string text) {
        bool show = true;
        if (kind == StatusKind::Connected)
            _outage = false;
        else if (_outage)
            show = false;
        else if (kind == StatusKind::Problem)
            _outage = true;
        _onStatus(std::move(text), show);
    }

    void ChatService::Stop() {
        _stopping = true;
        if (_thread.joinable())
            _thread.join();
        if (_viewerThread.joinable())
            _viewerThread.join();
    }

    void ChatService::InvalidateViewers() {
        std::lock_guard lock(_viewerLock);
        ++_viewerGeneration;
        _viewerFailures = 0;
        _viewers = -1;
    }

    void ChatService::RecordViewers(uint64_t generation, std::optional<int> count) {
        std::lock_guard lock(_viewerLock);
        if (generation != _viewerGeneration)
            return;
        if (count) {
            _viewerFailures = 0;
            _viewers = *count;
        } else if (_viewerFailures < 3 && ++_viewerFailures == 3) {
            _viewers = -1;
        }
    }

    void ChatService::RunViewers() {
        using namespace std::chrono_literals;
        // Its own connection: HttpClient isn't thread-safe, and the chat
        // thread's client is busy with chat.
        std::unique_ptr<Net::HttpClient> http;
        while (!_stopping) {
            if (!GetConfig().showViewerCounts) {
                InvalidateViewers();
                SleepFor(1s);
                continue;
            }
            uint64_t generation;
            {
                std::lock_guard lock(_viewerLock);
                generation = _viewerGeneration;
            }
            std::optional<int> count;
            try {
                if (!http)
                    http = std::make_unique<Net::HttpClient>(_stopping);
                count = FetchViewers(*http);
            } catch (std::exception const& ex) {
                if (_stopping)
                    break;
                DEBUG("Viewer count failed: {}", ex.what());
            }
            if (GetConfig().showViewerCounts)
                RecordViewers(generation, count);
            // Wait 30 s, but notice the toggle (or a stop) within a second.
            for (int i = 0; i < 30 && !_stopping && GetConfig().showViewerCounts; i++)
                SleepFor(1s);
        }
    }

    bool ChatService::SleepFor(std::chrono::milliseconds duration) const {
        constexpr std::chrono::milliseconds slice(250);
        while (duration.count() > 0 && !_stopping) {
            auto step = std::min(duration, slice);
            std::this_thread::sleep_for(step);
            duration -= step;
        }
        return !_stopping;
    }
}
