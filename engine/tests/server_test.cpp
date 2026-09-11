#include "loglens/client.h"
#include "loglens/codec.h"
#include "loglens/engine.h"
#include "loglens/server.h"
#include "test_util.h"

#include <gtest/gtest.h>

#include <thread>

using namespace loglens;
using loglens::test::make_entry;
using loglens::test::TempDir;

namespace {

struct Fixture {
    TempDir dir;
    std::unique_ptr<Engine> engine;
    std::unique_ptr<Server> server;

    Fixture() {
        EngineOptions o;
        o.data_dir = dir.path();
        o.fsync = FsyncPolicy::Never;
        o.query_threads = 2;
        engine = std::make_unique<Engine>(o);
        ServerOptions so;
        so.host = "127.0.0.1";
        so.port = 0;
        so.metrics_port = 0;
        so.max_connections = 8;
        server = std::make_unique<Server>(*engine, so);
        server->start();
    }
    ~Fixture() {
        server->stop();
        engine->close();
    }
};

}  // namespace

TEST(Server, IngestQueryStatsRoundTrip) {
    Fixture f;
    Client c("127.0.0.1", f.server->port());
    c.ping();
    const auto ack = c.ingest({make_entry(10, Level::Error, "auth", "token expired for user 42", "proj"),
                               make_entry(20, Level::Info, "auth", "login ok", "proj"),
                               make_entry(30, Level::Error, "auth", "token expired again", "other")});
    EXPECT_EQ(ack.first_id, 0u);
    EXPECT_EQ(ack.count, 3u);

    SearchRequest r;
    r.query = "token expired";
    r.project = "proj";
    const auto res = c.query(r);
    EXPECT_EQ(res["total"], 1);
    ASSERT_EQ(res["hits"].size(), 1u);
    EXPECT_EQ(res["hits"][0]["message"], "token expired for user 42");
    EXPECT_EQ(res["hits"][0]["level"], "error");
    EXPECT_EQ(res["hits"][0]["ts"], 10);

    const auto s = c.stats();
    EXPECT_EQ(s["documents"], 3);
    EXPECT_EQ(s["ingested_total"], 3);
}

TEST(Server, QueryErrorsComeBackAsErrorFrames) {
    Fixture f;
    Client c("127.0.0.1", f.server->port());
    SearchRequest r;
    r.query = "a OR";
    try {
        c.query(r);
        FAIL() << "expected error";
    } catch (const ServerError& e) {
        EXPECT_EQ(e.code, "bad_query");
    }
    // Connection stays usable after an application-level error.
    c.ping();
    try {
        c.call(protocol::MsgType::Query, "{not json");
        FAIL();
    } catch (const ServerError& e) {
        EXPECT_EQ(e.code, "bad_request");
    }
    try {
        c.call(static_cast<protocol::MsgType>(0x42), "");
        FAIL();
    } catch (const ServerError& e) {
        EXPECT_EQ(e.code, "bad_request");
    }
    try {
        c.call(protocol::MsgType::Ingest, "\x05\x00\x00\x00garbage");
        FAIL();
    } catch (const ServerError& e) {
        EXPECT_EQ(e.code, "bad_request");
    }
    c.ping();
}

TEST(Server, OversizedFrameClosesConnection) {
    Fixture f;
    auto s = net::Socket::connect("127.0.0.1", f.server->port());
    std::string header;
    codec::put_u32(header, protocol::kMaxFrameBytes + 1);
    codec::put_u8(header, 1);
    s.write_all(header);
    char buf[5];
    ASSERT_TRUE(s.read_exact(buf, 5));
    EXPECT_EQ(static_cast<std::uint8_t>(buf[4]), 0xFF);
}

TEST(Server, ManyConcurrentClients) {
    Fixture f;
    std::vector<std::thread> ts;
    for (int t = 0; t < 6; ++t) {
        ts.emplace_back([&] {
            Client c("127.0.0.1", f.server->port());
            for (int i = 0; i < 20; ++i) {
                std::vector<LogEntry> batch;
                for (int k = 0; k < 50; ++k) batch.push_back(make_entry(1 + k, Level::Info, "svc", "concurrent line"));
                c.ingest(batch);
            }
        });
    }
    for (auto& t : ts) t.join();
    Client c("127.0.0.1", f.server->port());
    SearchRequest r;
    r.query = "concurrent";
    r.limit = 0;
    EXPECT_EQ(c.query(r)["total"], 6 * 20 * 50);
}

TEST(Server, MetricsEndpointServesPrometheusText) {
    TempDir dir;
    EngineOptions o;
    o.data_dir = dir.path();
    o.fsync = FsyncPolicy::Never;
    Engine engine(o);
    ServerOptions so;
    so.host = "127.0.0.1";
    so.port = 0;
    so.metrics_port = 0;
    Server server(engine, so);
    server.start();
    auto s = net::Socket::connect("127.0.0.1", server.metrics_port());
    s.write_all("GET /metrics HTTP/1.1\r\nHost: x\r\n\r\n");
    std::string resp;
    char buf[4096];
    while (auto n = s.read_some(buf, sizeof(buf))) resp.append(buf, n);
    EXPECT_EQ(resp.rfind("HTTP/1.1 200 OK", 0), 0u);
    EXPECT_NE(resp.find("loglens_documents 0"), std::string::npos);
    server.stop();
}
