// The LVGL renderer on the host, drawing another node's pages: its client
// speaks API envelopes on stdin/stdout, which scripts/lcd_relay.py bridges
// to a node's serial console (an LCD remote's, whose /peers reach the nodes
// around it). For a page that misbehaves on a board: here it runs under
// the sanitizers, on the board's data.
//
//   uv run --with pyserial python scripts/lcd_relay.py /dev/cu.wchusbserial1120 -- \
//       ./build/tesserui_lcd_relay --shots /tmp/shots /peers/soleil/drivers /peers/soleil/sys/network
//
// Each path is opened in turn (inside /peers/<name> for a peer's, or
// --root), held for --hold ms, screenshotted, then left.
// --width/--height: the screen (240x320 is portrait). --stack KB: the UI
// runs in a thread with that stack (the ESP32 remotes have 12 KB, but host
// frames differ; build without sanitizers to compare); an overflow prints
// a backtrace. The envelopes go to stderr.
//
// A reply larger than the console sends comes back too_large: a value is
// then read again child by child, so the page gets all of it (a gateway's
// LocalClient has no such limit). Requests wait for each other's replies:
// nodes behind a gateway answer one at a time.
#include <execinfo.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "TesserAPI.h"
#include "lcd_host.h"
#include "tesserui/lvgl_ui.h"

namespace {

class RelayClient : public tesser::ApiClient {
public:
    using Raw = std::function<void(tesser::Status, std::string)>;

    RelayClient() : ApiClient(64) {}

    bool request(tesser::Op op, std::string_view path, std::string_view body, ResponseHandler done,
                 const tesser::Query& q) override {
        JsonDocument env;
        std::string named = tesser::toString(op);
        if (q.ceiling < tesser::Access::Admin) named += std::string("@") + tesser::toString(q.ceiling);
        env["op"] = named;
        std::string at = path.empty() ? std::string("/") : std::string(path);
        env["path"] = at;
        bool options = false;
        if (q.depth >= 0) env["depth"] = q.depth, options = true;
        if (!q.keys.empty()) env["keys"] = std::string(q.keys), options = true;
        if (!q.exclude.empty()) env["exclude"] = std::string(q.exclude), options = true;
        if (q.view != tesser::View::Value) {
            env["view"] = q.view == tesser::View::Schema ? "schema" : q.view == tesser::View::Hash ? "hash" : "info";
            options = true;
        }
        if (!q.remotes) env["remotes"] = false, options = true;
        if (op == tesser::Op::Subscribe) {
            if (q.interval) env["interval"] = q.interval, options = true;
            if (!q.changes) env["changes"] = false, options = true;
            if (!q.events) {
                env["events"] = false;
                options = true;
            } else if (!q.eventHint.empty()) {
                env["events"] = std::string(q.eventHint);
                options = true;
            }
            if (!q.snapshot) env["snapshot"] = false, options = true;
        }
        if (op == tesser::Op::Set && !q.persist) env["persist"] = false;
        if (options) env["v"] = 2;
        if (!body.empty()) env["body"] = serialized(std::string(body));
        bool value = q.view == tesser::View::Value && (op == tesser::Op::Get || op == tesser::Op::Subscribe);
        std::shared_ptr<tesser::ClientInbox> inbox = inbox_;
        send(env, [this, value, at, done, inbox](tesser::Status s, std::string reply) {
            if (s == tesser::Status::TooLarge && value) {
                fprintf(stderr, "   too large: %s read child by child\n", at.c_str());
                pieces(at, [done, inbox](tesser::Status s2, std::string b) { inbox->response(done, s2, std::move(b)); });
                return;
            }
            inbox->response(done, s, std::move(reply));
        });
        return true;
    }

    // Reads stdin; delivers replies (to process()) and notifications.
    void pump() {
        char buf[4096];
        for (;;) {
            ssize_t n = read(0, buf, sizeof buf);
            if (n <= 0) break;
            in_.append(buf, static_cast<size_t>(n));
        }
        size_t nl;
        while ((nl = in_.find('\n')) != std::string::npos) {
            std::string line = in_.substr(0, nl);
            in_.erase(0, nl + 1);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (line.empty()) continue;
            if (line[0] != '{') {
                fprintf(stderr, "   %s\n", line.c_str());  // the console's log
                continue;
            }
            JsonDocument doc;
            if (deserializeJson(doc, line)) continue;
            fprintf(stderr, "<< %.200s%s\n", line.c_str(), line.size() > 200 ? "..." : "");
            if (doc["id"].is<uint32_t>() && waiting_ && doc["id"].as<uint32_t>() == waitingId_) {
                tesser::Status s = tesser::Status::Internal;
                tesser::parseStatus(doc["status"] | "internal", s);
                std::string body;
                serializeJson(doc["body"], body);
                Raw cb = std::move(waiting_);
                waiting_ = nullptr;
                cb(s, std::move(body));
                next();
            } else if (!doc["id"].is<uint32_t>()) {
                inbox_->notification(line);
            }
        }
    }

    bool idle() const { return !waiting_ && queue_.empty(); }

private:
    struct Out {
        JsonDocument env;
        Raw done;
    };

    void send(JsonDocument& env, Raw done) {
        queue_.push_back(Out{std::move(env), std::move(done)});
        if (!waiting_) next();
    }
    void next() {
        if (queue_.empty()) return;
        Out o = std::move(queue_.front());
        queue_.pop_front();
        waitingId_ = ++id_;
        o.env["id"] = waitingId_;
        waiting_ = std::move(o.done);
        std::string line;
        serializeJson(o.env, line);
        fprintf(stderr, ">> %s\n", line.c_str());
        line += '\n';
        fwrite(line.data(), 1, line.size(), stdout);
        fflush(stdout);
    }
    void get(const std::string& path, int depth, Raw done) {
        JsonDocument env;
        env["op"] = "get";
        env["path"] = path;
        if (depth >= 0) {
            env["depth"] = depth;
            env["v"] = 2;
        }
        send(env, std::move(done));
    }
    // A value too large for one reply: its object children one by one.
    void pieces(const std::string& path, Raw done) {
        get(path, -1, [this, path, done](tesser::Status s, std::string body) {
            if (s != tesser::Status::TooLarge) return done(s, std::move(body));
            get(path, 1, [this, path, done](tesser::Status s1, std::string top) {
                if (s1 != tesser::Status::Ok) return done(s1, std::move(top));
                auto doc = std::make_shared<JsonDocument>();
                deserializeJson(*doc, top);
                auto keys = std::make_shared<std::vector<std::string>>();
                for (JsonPair kv : doc->as<JsonObject>()) {
                    if (kv.value().is<JsonObject>() && kv.value().size() == 0) keys->push_back(kv.key().c_str());
                }
                auto step = std::make_shared<std::function<void(size_t)>>();
                std::weak_ptr<std::function<void(size_t)>> weak = step;
                *step = [this, doc, keys, path, done, weak](size_t i) {
                    if (i == keys->size()) {
                        std::string out;
                        serializeJson(*doc, out);
                        return done(tesser::Status::Ok, std::move(out));
                    }
                    std::string key = (*keys)[i];
                    auto self = weak.lock();
                    pieces(path + "/" + key, [doc, key, self, i](tesser::Status s2, std::string b) {
                        if (s2 == tesser::Status::Ok) {
                            JsonDocument child;
                            deserializeJson(child, b);
                            (*doc)[key] = child;
                        }
                        (*self)(i + 1);
                    });
                };
                (*step)(0);
            });
        });
    }

    uint32_t id_ = 0;
    uint32_t waitingId_ = 0;
    Raw waiting_;
    std::deque<Out> queue_;
    std::string in_;
};

struct Options {
    const char* shots = nullptr;
    std::string root;
    int32_t width = 320, height = 240;
    uint32_t hold = 6000;
    size_t stackKb = 0;
    std::vector<std::string> paths;
};
Options opt;

int objects(lv_obj_t* o) {
    int n = 1;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) n += objects(lv_obj_get_child(o, static_cast<int32_t>(i)));
    return n;
}

void run() {
    lv_init();
    RelayClient client;
    lcd::Screen screen(opt.width, opt.height);
    {
        tesserui::LvglUi ui(client, screen.display());
        auto each = [&] {
            client.pump();
            ui.loop();
        };
        // Real time: the node answers at its pace.
        auto wait = [&](uint32_t ms) {
            for (uint32_t t = 0; t < ms; t += 20) {
                screen.run(20, each);
                usleep(20000);
            }
        };
        ui.begin("/");
        wait(1500);
        for (const std::string& p : opt.paths) {
            fprintf(stderr, "=== open %s\n", p.c_str());
            // A peer's page opens inside the peer, as tapping it would.
            std::string root = opt.root;
            if (root.empty() && p.rfind("/peers/", 0) == 0) root = p.substr(0, p.find('/', 7));
            ui.open(p, root);
            wait(opt.hold);
            fprintf(stderr, "=== shown %s: %d objects%s\n", p.c_str(),
                    objects(lv_display_get_screen_active(screen.display())), ui.loading() ? ", still loading" : "");
            if (opt.shots) {
                std::string name = p;
                for (char& c : name) {
                    if (c == '/') c = '_';
                }
                screen.png(std::string(opt.shots) + "/" + (name.size() > 1 ? name.substr(1) : "root") + ".png");
            }
            ui.back();
            wait(300);
        }
    }  // the UI unsubscribes
    for (int i = 0; i < 100 && !client.idle(); i++) {
        client.pump();
        usleep(20000);
    }
}

void onSegv(int) {
    void* frames[300];
    int n = backtrace(frames, 300);
    fprintf(stderr, "SIGSEGV (a stack overflow, with --stack?), %d frames:\n", n);
    backtrace_symbols_fd(frames, n, 2);
    _exit(3);
}

void* thread(void*) {
    run();
    return nullptr;
}

}  // namespace

int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--shots" && i + 1 < argc) {
            opt.shots = argv[++i];
        } else if (a == "--root" && i + 1 < argc) {
            opt.root = argv[++i];
        } else if (a == "--width" && i + 1 < argc) {
            opt.width = atoi(argv[++i]);
        } else if (a == "--height" && i + 1 < argc) {
            opt.height = atoi(argv[++i]);
        } else if (a == "--hold" && i + 1 < argc) {
            opt.hold = static_cast<uint32_t>(atoi(argv[++i]));
        } else if (a == "--stack" && i + 1 < argc) {
            opt.stackKb = static_cast<size_t>(atoi(argv[++i]));
        } else if (!a.empty() && a[0] == '/') {
            opt.paths.push_back(a);
        } else {
            fprintf(stderr, "usage: tesserui_lcd_relay [--shots DIR] [--root /peers/NAME] [--width N] [--height N]\n"
                            "                          [--hold MS] [--stack KB] PATH...\n");
            return 2;
        }
    }
    fcntl(0, F_SETFL, fcntl(0, F_GETFL) | O_NONBLOCK);
    if (!opt.stackKb) {
        run();
        return 0;
    }
    static char alt[1 << 16];
    stack_t ss = {};
    ss.ss_sp = alt;
    ss.ss_size = sizeof alt;
    sigaltstack(&ss, nullptr);
    struct sigaction sa = {};
    sa.sa_handler = onSegv;
    sa.sa_flags = SA_ONSTACK;
    sigaction(SIGSEGV, &sa, nullptr);
    sigaction(SIGBUS, &sa, nullptr);
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    if (pthread_attr_setstacksize(&attr, opt.stackKb * 1024) != 0) {
        fprintf(stderr, "--stack %zu: refused (below PTHREAD_STACK_MIN?)\n", opt.stackKb);
        return 2;
    }
    pthread_t t;
    pthread_create(&t, &attr, thread, nullptr);
    pthread_join(t, nullptr);
    return 0;
}
