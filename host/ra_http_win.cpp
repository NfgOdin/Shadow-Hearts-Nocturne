// WinHTTP transport for RetroAchievements: one worker thread, requests in order, the same User-Agent on every request
// (RA groups a player's session by it, docs.retroachievements.org/general/recomps-and-decomps.html).

#include "retro_achievements.hpp"

#include <condition_variable>
#include <deque>
#include <thread>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#endif

namespace nocturne::ra {

#ifdef _WIN32
namespace {

std::wstring widen(const std::string &s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

constexpr int kRetryable = -2;  // RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR: rcheevos tries again later

class WinHttpTransport final : public Transport {
public:
    explicit WinHttpTransport(std::string ua) {
        session_ = WinHttpOpen(widen(ua).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                               WINHTTP_NO_PROXY_BYPASS, 0);
        if (session_) WinHttpSetTimeouts(session_, 10000, 10000, 15000, 30000);
        worker_ = std::thread([this] { run(); });
    }

    ~WinHttpTransport() override {
        WinHttpTransport::stop();
        if (session_) WinHttpCloseHandle(session_);
    }

    void stop() override {
        std::deque<std::pair<HttpRequest, std::function<void(HttpResponse)>>> unsent;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            stop_ = true;
            unsent.swap(queue_);
        }
        cv_.notify_all();
        if (worker_.joinable()) worker_.join();
        // Answered, not dropped: rcheevos frees what it keeps for a request only in its answer.
        for (auto &job : unsent) job.second(refused_response());
    }

    void send(const HttpRequest &request, std::function<void(HttpResponse)> done) override {
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (!stop_) {
                queue_.emplace_back(request, std::move(done));
                cv_.notify_one();
                return;
            }
        }
        done(refused_response());  // outside the lock: the answer may send again
    }

private:
    void run() {
        for (;;) {
            std::pair<HttpRequest, std::function<void(HttpResponse)>> job;
            {
                std::unique_lock<std::mutex> lk(mutex_);
                cv_.wait(lk, [this] { return stop_ || !queue_.empty(); });
                if (stop_) return;
                job = std::move(queue_.front());
                queue_.pop_front();
            }
            HttpResponse resp = perform(job.first);
            // The answer may lead rcheevos to send the next request from inside this call; send() only queues.
            job.second(std::move(resp));
        }
    }

    HttpResponse perform(const HttpRequest &req) const {
        HttpResponse out;
        out.status = kRetryable;
        if (!session_) return out;
        const std::wstring url = widen(req.url);
        URL_COMPONENTS uc{};
        uc.dwStructSize = sizeof uc;
        wchar_t host[256] = {};
        wchar_t path[4096] = {};
        uc.lpszHostName = host;
        uc.dwHostNameLength = 256;
        uc.lpszUrlPath = path;
        uc.dwUrlPathLength = 4096;
        uc.dwExtraInfoLength = static_cast<DWORD>(-1);
        if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
            out.status = -1;  // RC_API_SERVER_RESPONSE_CLIENT_ERROR: a URL we cannot use will not get better
            return out;
        }
        std::wstring object(uc.lpszUrlPath, uc.dwUrlPathLength);
        if (uc.lpszExtraInfo && uc.dwExtraInfoLength) object.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
        const bool https = uc.nScheme == INTERNET_SCHEME_HTTPS;

        HINTERNET connect = WinHttpConnect(session_, host, uc.nPort, 0);
        if (!connect) return out;
        const bool post = !req.post_data.empty();
        HINTERNET request = WinHttpOpenRequest(connect, post ? L"POST" : L"GET", object.c_str(), nullptr,
                                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                               https ? WINHTTP_FLAG_SECURE : 0);
        if (!request) {
            WinHttpCloseHandle(connect);
            return out;
        }
        std::wstring headers;
        if (post) headers = L"Content-Type: " + widen(req.content_type.empty() ? "application/x-www-form-urlencoded"
                                                                                : req.content_type);
        const BOOL sent = WinHttpSendRequest(
            request, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
            headers.empty() ? 0 : static_cast<DWORD>(-1L), post ? const_cast<char *>(req.post_data.data()) : nullptr,
            static_cast<DWORD>(req.post_data.size()), static_cast<DWORD>(req.post_data.size()), 0);
        if (sent && WinHttpReceiveResponse(request, nullptr)) {
            DWORD status = 0, size = sizeof status;
            if (WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
                std::string body;
                for (;;) {
                    DWORD avail = 0;
                    if (!WinHttpQueryDataAvailable(request, &avail) || avail == 0) break;
                    if (body.size() + avail > (8u << 20)) break;  // no RA answer is near this
                    const std::size_t at = body.size();
                    body.resize(at + avail);
                    DWORD got = 0;
                    if (!WinHttpReadData(request, body.data() + at, avail, &got)) {
                        body.resize(at);
                        break;
                    }
                    body.resize(at + got);
                }
                out.status = static_cast<int>(status);
                out.body = std::move(body);
            }
        }
        WinHttpCloseHandle(request);
        WinHttpCloseHandle(connect);
        return out;
    }

    HINTERNET session_ = nullptr;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::pair<HttpRequest, std::function<void(HttpResponse)>>> queue_;
    bool stop_ = false;
    std::thread worker_;
};

}  // namespace

std::unique_ptr<Transport> make_winhttp_transport(std::string ua) {
    return std::make_unique<WinHttpTransport>(std::move(ua));
}
#else
std::unique_ptr<Transport> make_winhttp_transport(std::string) { return nullptr; }
#endif

}  // namespace nocturne::ra
