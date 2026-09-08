// loglens-engine: runs the engine behind the TCP protocol server.
#include "loglens/engine.h"
#include "loglens/server.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

namespace {

std::atomic<bool> g_stop{false};
extern "C" void on_signal(int) { g_stop = true; }

void usage() {
    std::cout <<
        "usage: loglens-engine [options]\n"
        "  --data-dir DIR        data directory (default ./data)\n"
        "  --host HOST           listen address (default 0.0.0.0)\n"
        "  --port N              protocol port (default 7070)\n"
        "  --metrics-port N      HTTP /metrics port, 0 disables (default 9464)\n"
        "  --memtable-mb N       flush threshold (default 64)\n"
        "  --fsync MODE          always | interval | never (default always)\n"
        "  --max-segments N      merge trigger (default 8)\n"
        "  --query-threads N     0 = number of cores (default 0)\n"
        "  --max-connections N   default 64\n"
        "Every option can also be set via env, e.g. LOGLENS_PORT=7070.\n";
}

std::string env_or(const char* name, std::string fallback) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : fallback;
}

}  // namespace

int main(int argc, char** argv) {
    loglens::EngineOptions eo;
    loglens::ServerOptions so;
    std::string fsync = env_or("LOGLENS_FSYNC", "always");
    eo.data_dir = env_or("LOGLENS_DATA_DIR", "data");
    so.host = env_or("LOGLENS_HOST", "0.0.0.0");
    so.port = static_cast<std::uint16_t>(std::stoi(env_or("LOGLENS_PORT", "7070")));
    int metrics_port = std::stoi(env_or("LOGLENS_METRICS_PORT", "9464"));
    eo.memtable_bytes = std::stoull(env_or("LOGLENS_MEMTABLE_MB", "64")) << 20;
    eo.max_segments = std::stoull(env_or("LOGLENS_MAX_SEGMENTS", "8"));
    eo.query_threads = std::stoull(env_or("LOGLENS_QUERY_THREADS", "0"));
    so.max_connections = std::stoull(env_or("LOGLENS_MAX_CONNECTIONS", "64"));

    try {
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            auto next = [&]() -> std::string {
                if (i + 1 >= argc) throw std::invalid_argument("missing value for " + a);
                return argv[++i];
            };
            if (a == "--help" || a == "-h") { usage(); return 0; }
            else if (a == "--data-dir") eo.data_dir = next();
            else if (a == "--host") so.host = next();
            else if (a == "--port") so.port = static_cast<std::uint16_t>(std::stoi(next()));
            else if (a == "--metrics-port") metrics_port = std::stoi(next());
            else if (a == "--memtable-mb") eo.memtable_bytes = std::stoull(next()) << 20;
            else if (a == "--fsync") fsync = next();
            else if (a == "--max-segments") eo.max_segments = std::stoull(next());
            else if (a == "--query-threads") eo.query_threads = std::stoull(next());
            else if (a == "--max-connections") so.max_connections = std::stoull(next());
            else throw std::invalid_argument("unknown option " + a);
        }
        if (fsync == "always") eo.fsync = loglens::FsyncPolicy::Always;
        else if (fsync == "interval") eo.fsync = loglens::FsyncPolicy::Interval;
        else if (fsync == "never") eo.fsync = loglens::FsyncPolicy::Never;
        else throw std::invalid_argument("bad --fsync " + fsync);
        so.metrics_enabled = metrics_port > 0;
        so.metrics_port = static_cast<std::uint16_t>(metrics_port > 0 ? metrics_port : 0);
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        usage();
        return 2;
    }

    try {
        loglens::Engine engine(eo);
        const auto& r = engine.recovery();
        std::cout << "loglens: recovered " << r.segments_loaded << " segments, replayed "
                  << r.entries_replayed << " entries from " << r.wal_files << " WAL files in "
                  << r.millis << " ms" << (r.torn_bytes_truncated ? " (truncated torn WAL tail)" : "")
                  << std::endl;
        loglens::Server server(engine, so);
        server.start();
        std::cout << "loglens: listening on " << so.host << ":" << server.port();
        if (so.metrics_enabled) std::cout << ", metrics on :" << server.metrics_port() << "/metrics";
        std::cout << std::endl;

        std::signal(SIGINT, on_signal);
        std::signal(SIGTERM, on_signal);
        while (!g_stop) std::this_thread::sleep_for(std::chrono::milliseconds(200));

        std::cout << "loglens: shutting down (flushing memtable)..." << std::endl;
        server.stop();
        engine.close();
        std::cout << "loglens: bye" << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "loglens: fatal: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}
