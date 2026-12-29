#include <doctest/doctest.h>

#include "app/runtime.hpp"
#include "config/config.hpp"
#include "config/store.hpp"
#include "domain/scan.hpp"
#include "layout/book.hpp"
#include "layout/migrate.hpp"
#include "media/timebase.hpp"
#include "nmos/ids.hpp"
#include "ops/api.hpp"
#include "ops/metrics.hpp"
#include "util/atomicfile.hpp"
#include "util/jsonutil.hpp"
#include "util/uuid.hpp"

#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>

using namespace mv;

TEST_CASE("video format tokens")
{
    auto const p50 = parseVideoFormat("1920x1080p50");
    CHECK(p50.width == 1920);
    CHECK(p50.height == 1080);
    CHECK(p50.rateNum == 50);
    CHECK(p50.rateDen == 1);
    CHECK(p50.token() == "1920x1080p50");
    auto const drop = parseVideoFormat("3840x2160p5994");
    CHECK(drop.rateNum == 60000);
    CHECK(drop.rateDen == 1001);
    CHECK(drop.token() == "3840x2160p5994");
    CHECK_THROWS_AS(parseVideoFormat("1920x1080i25"), ConfigError);
    CHECK_THROWS_AS(parseVideoFormat("1921x1080p50"), ConfigError);
}

TEST_CASE("config precedence and validation")
{
    std::map<std::string, std::string> env{{"MV_MAX_INPUTS", "8"}, {"MV_BACKEND", "cpu"}};
    std::map<std::string, std::string> file{{"MV_MAX_INPUTS", "4"}, {"WEB_PORT", "18110"}, {"MV_OUTPUT_FORMAT", "1280x720p25"}};
    auto const cfg = loadConfig(env, file);
    CHECK(cfg.maxInputs == 8);
    CHECK(cfg.backend == "cpu");
    CHECK(cfg.webPort == 18110);
    CHECK(cfg.outputFormat.height == 720);
    CHECK(cfg.nmosSeed.find("multiviewer") != std::string::npos);
    CHECK_THROWS_AS(loadConfig({}, {{"MV_NO_SUCH", "1"}}), ConfigError);
    auto const withPins = loadConfig({{"NMOS_CPP_REF", "fe30384"}, {"MXL_REF", "218ddaa"}, {"PATH", "/usr/bin"}, {"MV_BACKEND", "cpu"}}, {});
    CHECK(withPins.backend == "cpu");
    CHECK_THROWS_AS(loadConfig({{"MV_MAX_INPUTS", "100"}}, {}), ConfigError);
    CHECK_THROWS_AS(loadConfig({{"WEB_PORT", "8110"}, {"NMOS_PORT", "8110"}, {"NMOS_ENABLE", "true"}}, {}), ConfigError);
    auto const aliased = loadConfig({{"MXL_OUTPUT_DOMAIN_DIR", "/tmp/mv-alias"}, {"NMOS_ENABLE", "false"}}, {});
    CHECK(aliased.outputDomainDir == "/tmp/mv-alias");
    auto const primary = loadConfig({{"MV_OUTPUT_DOMAIN_DIR", "/tmp/mv-primary"}, {"MXL_OUTPUT_DOMAIN_DIR", "/tmp/mv-alias"}, {"NMOS_ENABLE", "false"}}, {});
    CHECK(primary.outputDomainDir == "/tmp/mv-primary");
    auto const query = loadConfig({{"NMOS_REGISTRY_ADDRESS", "10.1.1.9"}, {"NMOS_REGISTRY_PORT", "4000"}, {"NMOS_HOST_ADDRESS", "10.1.1.8"}, {"NMOS_ENABLE", "true"}}, {});
    CHECK(query.nmosQueryAddress == "10.1.1.9");
    CHECK(query.nmosQueryPort == 4001);
    auto const tags = loadConfig({{"NMOS_ENABLE", "false"}, {"NMOS_TAGS", "{\"urn:x-example:production\":[\"show\"],\"urn:x-example:function\":[\"mv1\"]}"}}, {});
    CHECK(tags.nmosTags.at("urn:x-example:production").at(0) == "show");
    CHECK(tags.cleanupOnExit == false);
    CHECK(tags.stateDir == "/config");
    CHECK_THROWS_AS(loadConfig({{"NMOS_HOST_ADDRESS", "127.0.0.1"}, {"NMOS_ENABLE", "true"}}, {}), ConfigError);
    CHECK_THROWS_AS(loadConfig({{"NMOS_HOST_ADDRESS", "0.0.0.0"}, {"NMOS_ENABLE", "true"}}, {}), ConfigError);
    CHECK_THROWS_AS(loadConfig({{"NMOS_HOST_ADDRESS", "multiviewer.local"}, {"NMOS_ENABLE", "true"}}, {}), ConfigError);
    CHECK_THROWS_AS(loadConfig({{"NMOS_TAGS", "[]"}, {"NMOS_ENABLE", "false"}}, {}), ConfigError);
    CHECK_THROWS_AS(loadConfig({{"NMOS_REGISTRY_PORT", "65535"}, {"NMOS_ENABLE", "false"}}, {}), ConfigError);
    auto const queryOverride = loadConfig(
        {{"NMOS_REGISTRY_ADDRESS", "10.1.1.9"},
         {"NMOS_REGISTRY_PORT", "4000"},
         {"NMOS_QUERY_ADDRESS", "10.2.2.9"},
         {"NMOS_QUERY_PORT", "4100"},
         {"NMOS_HOST_ADDRESS", "10.1.1.8"},
         {"NMOS_LABEL", "wall"},
         {"MXL_OUTPUT_DOMAIN_ID", "dddddddd-dddd-4ddd-8ddd-dddddddddddd"},
         {"MXL_CLEANUP_ON_EXIT", "true"},
         {"NMOS_ENABLE", "true"}},
        {});
    CHECK(queryOverride.nmosQueryAddress == "10.2.2.9");
    CHECK(queryOverride.nmosQueryPort == 4100);
    CHECK(queryOverride.nmosLabel == "wall");
    CHECK(queryOverride.outputDomainId == "dddddddd-dddd-4ddd-8ddd-dddddddddddd");
    CHECK(queryOverride.cleanupOnExit);
}

TEST_CASE("MV_TIMEZONE takes an IANA zone of the zone database; info reports the zone of the clocks")
{
    CHECK(knownTimeZone("Europe/Zurich"));
    CHECK(knownTimeZone("UTC"));
    CHECK(knownTimeZone("America/Argentina/Buenos_Aires"));
    CHECK_FALSE(knownTimeZone("Mars/Olympus_Mons"));
    CHECK_FALSE(knownTimeZone("../../etc/passwd"));
    CHECK_FALSE(knownTimeZone("/usr/share/zoneinfo/UTC"));
    CHECK_FALSE(knownTimeZone("Europe/Zurich "));
    CHECK_FALSE(knownTimeZone("leapseconds")); // a text file of the database, not a zone
    CHECK(loadConfig({{"NMOS_ENABLE", "false"}, {"MV_TIMEZONE", "Europe/Zurich"}}, {}).timezone == "Europe/Zurich");
    CHECK(loadConfig({{"NMOS_ENABLE", "false"}}, {}).timezone.empty());
    CHECK_THROWS_AS(loadConfig({{"NMOS_ENABLE", "false"}, {"MV_TIMEZONE", "CET-1CEST"}}, {}), ConfigError);

    // main() sets TZ from MV_TIMEZONE; local time then follows the zone database.
    char const* before = std::getenv("TZ");
    std::string const saved = before != nullptr ? before : "";
    setenv("TZ", "Europe/Zurich", 1);
    tzset();
    CHECK(localZoneName() == "Europe/Zurich");
    std::time_t const winter = 1768478400; // 2026-01-15 12:00:00 UTC
    std::time_t const summer = 1784116800; // 2026-07-15 12:00:00 UTC
    std::tm tm{};
    localtime_r(&winter, &tm);
    CHECK(tm.tm_hour == 13);
    localtime_r(&summer, &tm);
    CHECK(tm.tm_hour == 14);
    auto const offset = utcOffsetSeconds();
    CHECK((offset == 3600 || offset == 7200));
    std::map<std::string, std::string> env{{"NMOS_ENABLE", "false"}, {"MV_BACKEND", "cpu"}};
    ConfigStore store(env, std::nullopt);
    auto const cfg = store.effectiveConfig();
    LayoutBookStore layouts(cfg.maxInputs, cfg.activeLayout, "");
    RuntimeModel runtime(cfg);
    Metrics metrics;
    Api api(cfg, store, layouts, runtime, metrics);
    std::string error;
    auto const info = json::parse(api.handle(HttpRequest{"GET", "/api/v1/info", {}, {}, {}}).body, error);
    REQUIRE(error.empty());
    CHECK(info.get("timezone").get<std::string>() == "Europe/Zurich");
    CHECK(info.get("utc_offset_s").get<double>() == doctest::Approx(offset));
    setenv("TZ", ":UTC", 1);
    tzset();
    CHECK(localZoneName() == "UTC");
    CHECK(utcOffsetSeconds() == 0);
    if (before != nullptr)
    {
        setenv("TZ", saved.c_str(), 1);
    }
    else
    {
        unsetenv("TZ");
    }
    tzset();
}

TEST_CASE("config file layer")
{
    auto const dir = std::string("/tmp/mv-config-test");
    std::system(("mkdir -p " + dir).c_str());
    auto const path = dir + "/mv.json";
    {
        std::ofstream out(path);
        out << "{\"MV_BACKEND\":\"cpu\",\"WEB_PORT\":\"18111\"}";
    }
    ConfigStore store({{"MV_MAX_INPUTS", "4"}}, path);
    auto const cfg = store.effectiveConfig();
    CHECK(cfg.backend == "cpu");
    CHECK(cfg.maxInputs == 4);
    CHECK(store.sourceOf("MV_BACKEND") == SettingSource::File);
    CHECK(store.sourceOf("MV_MAX_INPUTS") == SettingSource::Env);
    auto const updated = store.update({{"MV_HOLD_MS", std::string("250")}});
    CHECK(std::holds_alternative<ConfigStore::UpdateResult>(updated));
    CHECK(store.effectiveConfig().holdMs == 250);
    auto const rejected = store.update({{"MV_MAX_INPUTS", std::string("3")}});
    CHECK(std::holds_alternative<std::string>(rejected));
    ConfigStore envAlias({{"MXL_OUTPUT_DOMAIN_DIR", "/tmp/from-env"}, {"NMOS_ENABLE", "false"}}, path);
    auto const blocked = envAlias.update({{"MV_OUTPUT_DOMAIN_DIR", std::string("/tmp/from-file")}});
    CHECK(std::holds_alternative<std::string>(blocked));
    CHECK(envAlias.effectiveConfig().outputDomainDir == "/tmp/from-env");
    CHECK(envAlias.sourceOf("MV_OUTPUT_DOMAIN_DIR") == SettingSource::Env);
}

TEST_CASE("web disable keeps probes and blocks mutations")
{
    std::map<std::string, std::string> env{{"NMOS_ENABLE", "false"}, {"WEB_ENABLE", "false"}, {"MV_BACKEND", "cpu"}};
    ConfigStore store(env, std::nullopt);
    auto const cfg = store.effectiveConfig();
    LayoutBookStore layouts(cfg.maxInputs, cfg.activeLayout, "");
    RuntimeModel runtime(cfg);
    Metrics metrics;
    Api api(cfg, store, layouts, runtime, metrics);
    CHECK(api.handle(HttpRequest{"GET", "/api/v1/info", {}, {}, {}}).status == 200);
    CHECK(api.handle(HttpRequest{"GET", "/livez", {}, {}, {}}).status == 200);
    CHECK(api.handle(HttpRequest{"GET", "/metrics", {}, {}, {}}).status == 200);
    CHECK(api.handle(HttpRequest{"GET", "/preview.jpg", {}, {}, {}}).status == 404);
    CHECK(api.handle(HttpRequest{"POST", "/api/v1/config/import", {}, "{}", {}}).status == 404);
    CHECK(api.handle(HttpRequest{"GET", "/api/v1/config/export", {}, {}, {}}).status == 200);
}

TEST_CASE("layout routes decode percent-encoded names and keep the json valid")
{
    std::map<std::string, std::string> env{{"NMOS_ENABLE", "false"}, {"MV_BACKEND", "cpu"}};
    ConfigStore store(env, std::nullopt);
    auto const cfg = store.effectiveConfig();
    LayoutBookStore layouts(cfg.maxInputs, cfg.activeLayout, "");
    RuntimeModel runtime(cfg);
    Metrics metrics;
    Api api(cfg, store, layouts, runtime, metrics);
    // The UI encodes names: the preset "2+8" arrives as "2%2B8".
    CHECK(api.handle(HttpRequest{"POST", "/api/v1/layouts/2%2B8/activate", {}, {}, {}}).status == 200);
    CHECK(layouts.activeName() == "2+8");
    auto const body = R"({"version":1,"name":"ignored","background":"#203040","tiles":[{"id":"c","content":"clock","clock_style":"analog","rect":{"x":0,"y":0,"w":1,"h":1}}]})";
    CHECK(api.handle(HttpRequest{"PUT", "/api/v1/layouts/My%20%22wall%22", {}, body, {}}).status == 200);
    CHECK(layouts.layout("My \"wall\"")->name == "My \"wall\"");
    std::string error;
    auto const book = json::parse(api.handle(HttpRequest{"GET", "/api/v1/layouts", {}, {}, {}}).body, error);
    CHECK(error.empty());
    auto const info = json::parse(api.handle(HttpRequest{"GET", "/api/v1/info", {}, {}, {}}).body, error);
    CHECK(error.empty());
    CHECK(info.get("grid").get<double>() == doctest::Approx(24));
    CHECK(info.get("preview_fps").get<double>() == doctest::Approx(5));
    auto const inputs = json::parse(api.handle(HttpRequest{"GET", "/api/v1/inputs", {}, {}, {}}).body, error);
    CHECK(error.empty());
    CHECK(inputs.get("inputs").get(0).get("hold_dbfs").get<picojson::array>().size() == 16);
    CHECK(api.handle(HttpRequest{"GET", "/preview.jpg", "head=2", {}, {}}).status == 204);
}

TEST_CASE("inputs carry the TSL tally fields; layouts carry tally_text")
{
    std::map<std::string, std::string> env{{"NMOS_ENABLE", "false"}, {"MV_BACKEND", "cpu"}};
    ConfigStore store(env, std::nullopt);
    auto const cfg = store.effectiveConfig();
    auto const dir = std::string("/tmp/mv-tally-test");
    std::system(("rm -rf " + dir + " && mkdir -p " + dir).c_str());
    LayoutBookStore layouts(cfg.maxInputs, cfg.activeLayout, dir + "/layouts.json");
    RuntimeModel runtime(cfg);
    Metrics metrics;
    Api api(cfg, store, layouts, runtime, metrics);
    TallyUpdate update;
    update.lh = 1;
    update.rh = 2;
    update.textValue = "CAM 2";
    runtime.setTally(2, update);
    for (auto const* path : {"/api/v1/inputs", "/statusz"})
    {
        std::string error;
        auto const doc = json::parse(api.handle(HttpRequest{"GET", path, {}, {}, {}}).body, error);
        REQUIRE(error.empty());
        auto const& input = doc.get("inputs").get(1);
        CHECK(input.get("tsl_lh").get<double>() == 1);
        CHECK(input.get("tsl_rh").get<double>() == 2);
        CHECK(input.get("tsl_text_tally").get<double>() == 0);
        CHECK(input.get("tally").get<double>() == 2);
        CHECK(input.get("tsl_text").get<std::string>() == "CAM 2");
        CHECK(doc.get("inputs").get(0).get("tsl_lh").get<double>() == 0);
    }
    CHECK(api.eventsJson().find("\"tsl_lh\":1,\"tsl_rh\":2,\"tsl_text_tally\":0") != std::string::npos);

    auto const put = [&](std::string const& body) { return api.handle(HttpRequest{"PUT", "/api/v1/layouts/wall", {}, body, {}}); };
    auto const tile = std::string(R"({"id":"a","input":1,"tally_text":false,"rect":{"x":0,"y":0,"w":1,"h":1}})");
    auto const rejected = put(R"({"version":1,"name":"wall","tally_text":"on","tiles":[]})");
    CHECK(rejected.status == 400);
    CHECK(rejected.body.find("tally_text") != std::string::npos);
    CHECK(put(R"({"version":1,"name":"wall","tally_text":true,"tiles":[{"id":"a","tally_text":"off","rect":{"x":0,"y":0,"w":1,"h":1}}]})").status == 400);
    auto const saved = put(R"({"version":1,"name":"wall","tally_text":true,"tiles":[)" + tile + "]}");
    CHECK(saved.status == 200);
    CHECK(layouts.layout("wall")->tallyText);
    CHECK(layouts.layout("wall")->tiles[0].tallyText == false);
    auto const book = api.handle(HttpRequest{"GET", "/api/v1/layouts", {}, {}, {}}).body;
    CHECK(book.find(R"("name":"wall","background":"#101010","tally_text":true)") != std::string::npos);
    // Persisted: a restart reads the same values back.
    LayoutBookStore reloaded(cfg.maxInputs, cfg.activeLayout, dir + "/layouts.json");
    CHECK(reloaded.layout("wall")->tallyText);
    CHECK(reloaded.layout("wall")->tiles[0].tallyText == false);
}

TEST_CASE("outputs, deletes, and imports keep every head on a layout that exists")
{
    std::map<std::string, std::string> env{{"NMOS_ENABLE", "false"}, {"MV_BACKEND", "cpu"}, {"MV_OUTPUTS", "2"}};
    ConfigStore store(env, std::nullopt);
    auto const cfg = store.effectiveConfig();
    LayoutBookStore layouts(cfg.maxInputs, cfg.activeLayout, "");
    RuntimeModel runtime(cfg);
    Metrics metrics;
    Api api(cfg, store, layouts, runtime, metrics);
    auto const put = [&](std::string const& body) { return api.handle(HttpRequest{"PUT", "/api/v1/outputs/2", {}, body, {}}).status; };
    CHECK(put(R"({"layout":"nope"})") == 404);
    CHECK(put(R"({"audio_follow":17})") == 400);
    CHECK(put(R"({"audio_follow":-1})") == 400);
    CHECK(put(R"({"audio_follow":1.5})") == 400);
    CHECK(put(R"({"layout":"3x3","audio_follow":99})") == 400);
    CHECK(runtime.headLayout(2) != "3x3");
    CHECK(put(R"({"layout":"3x3","audio_follow":0})") == 200);
    CHECK(runtime.headLayout(2) == "3x3");
    CHECK(runtime.headAudioFollow(2) == 0);
    // A layout on a head cannot be deleted, even when it is not the book's active one.
    CHECK(api.handle(HttpRequest{"DELETE", "/api/v1/layouts/3x3", {}, {}, {}}).status == 409);
    // An import without that layout moves the head to the imported book's active layout.
    auto const doc = R"({"layouts":{"version":1,"active":"wall","layouts":[{"version":1,"name":"wall","tiles":[]},{"version":1,"name":"2x2","tiles":[]}]}})";
    auto const result = api.handle(HttpRequest{"POST", "/api/v1/config/import", {}, doc, {}});
    CHECK(result.status == 200);
    CHECK(result.body.find("\"heads_moved\":[2]") != std::string::npos);
    CHECK(runtime.headLayout(1) == "2x2");
    CHECK(runtime.headLayout(2) == "wall");
    // A book without layouts is refused.
    CHECK(api.handle(HttpRequest{"POST", "/api/v1/config/import", {}, R"({"layouts":{"version":1,"active":"x","layouts":[]}})", {}}).status == 400);
}

TEST_CASE("an unreadable layouts file is moved aside, an older one is repaired")
{
    auto const dir = std::string("/tmp/mv-layouts-test");
    std::system(("rm -rf " + dir + " && mkdir -p " + dir).c_str());
    auto const path = dir + "/layouts.json";
    {
        std::ofstream out(path);
        out << "{\"version\":1,\"active\":\"mine\",\"layouts\":[{\"version\":1,\"name\":\"mine\",\"tiles\":[{\"id\":\"a\",\"rect\":{\"x\":0,\"y\":0,\"w\":2,\"h\":1}}]}]}";
    }
    {
        LayoutBookStore broken(16, "2x2", path);
        CHECK(broken.activeName() == "2x2");
        CHECK(std::ifstream(path + ".bad").good());
        CHECK_FALSE(std::ifstream(path).good());
    }
    {
        std::ofstream out(path);
        out << "{\"version\":1,\"active\":\"mine\",\"layouts\":[{\"version\":1,\"name\":\"mine\",\"tiles\":[{\"id\":\"a\",\"zone_green\":-3,\"zone_amber\":-30,"
               "\"rect\":{\"x\":0,\"y\":0,\"w\":1,\"h\":1}}]}]}";
    }
    LayoutBookStore repaired(16, "2x2", path);
    CHECK(repaired.activeName() == "mine");
    CHECK(repaired.has("mine"));
    CHECK(repaired.has("4x4"));
    CHECK(repaired.layout("mine")->tiles[0].zoneGreen == doctest::Approx(-30));
}

namespace
{
std::string readFile(std::string const& path)
{
    std::ifstream in(path);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
} // namespace

TEST_CASE("a 1.1.x layout file: presets migrate once, active and head choices survive restarts")
{
    auto const dir = std::string("/tmp/mv-migrate-test");
    std::system(("rm -rf " + dir + " && mkdir -p " + dir).c_str());
    auto const path = dir + "/layouts.json";
    // As 1.1.3 wrote it: no preset_revision, no heads, active 3x3, one edited preset.
    LayoutBook old;
    old.active = "3x3";
    old.layouts = legacyPresets(16);
    old.layouts[5].tiles[0].umdText = "EDITED"; // 2+8
    auto body = bookToJson(old);
    auto const marker = std::string("\"preset_revision\":2,\"heads\":{},\"start_layouts\":{},");
    REQUIRE(body.find(marker) != std::string::npos);
    body.erase(body.find(marker), marker.size());
    {
        std::ofstream out(path);
        out << body;
    }
    {
        LayoutBookStore store(16, "2x2", path);
        // MV_ACTIVE_LAYOUT (2x2) is only the start of a book without a file.
        CHECK(store.startLayout(1, "2x2", false) == "3x3");
        CHECK(store.layout("4x4")->tiles[0].audioBars);
        CHECK_FALSE(store.layout("2+8")->tiles[0].audioBars);
        CHECK(store.layout("2+8")->tiles[0].umdText == "EDITED");
        CHECK(readFile(path + ".bak") == body);
    }
    auto const migrated = readFile(path);
    CHECK(migrated.find("\"preset_revision\":2") != std::string::npos);
    {
        // A second start changes nothing.
        LayoutBookStore again(16, "2x2", path);
        CHECK(readFile(path) == migrated);
        CHECK(again.startLayout(1, "2x2", false) == "3x3");
        again.saveHead(1, "4x4");
    }
    {
        LayoutBookStore third(16, "2x2", path);
        // Saved head layout, then MV_OUT<h>_LAYOUT, then the book's active layout.
        CHECK(third.startLayout(1, "2x2", false) == "4x4");
        CHECK(third.startLayout(2, "1+5", true) == "1+5");
        CHECK(third.startLayout(2, "nope", true) == "3x3");
        CHECK(third.activate("2+6", 2));
    }
    LayoutBookStore fourth(16, "2x2", path);
    CHECK(fourth.startLayout(1, "2x2", false) == "2+6");
    CHECK(fourth.startLayout(2, "1+5", true) == "2+6");
    CHECK(readFile(path + ".bak") == body);

    // PUT /api/v1/outputs/{h} saves the head's layout for the next start.
    std::map<std::string, std::string> env{{"NMOS_ENABLE", "false"}, {"MV_BACKEND", "cpu"}};
    ConfigStore store(env, std::nullopt);
    RuntimeModel runtime(store.effectiveConfig());
    Metrics metrics;
    Api api(store.effectiveConfig(), store, fourth, runtime, metrics);
    CHECK(api.handle(HttpRequest{"PUT", "/api/v1/outputs/1", {}, R"({"layout":"1+7"})", {}}).status == 200);
    LayoutBookStore fifth(16, "2x2", path);
    CHECK(fifth.startLayout(1, "2x2", false) == "1+7");
    auto const presets = api.handle(HttpRequest{"GET", "/api/v1/presets", {}, {}, {}});
    CHECK(presets.status == 200);
    CHECK(presets.body.find("\"audio_bars\":true") != std::string::npos);
}

TEST_CASE("use as start layout: a head comes back to it after a restart, the environment still wins")
{
    auto const dir = std::string("/tmp/mv-start-test");
    std::system(("rm -rf " + dir + " && mkdir -p " + dir).c_str());
    auto const path = dir + "/layouts.json";
    std::map<std::string, std::string> env{{"NMOS_ENABLE", "false"}, {"MV_BACKEND", "cpu"}, {"MV_OUTPUTS", "2"}};
    ConfigStore store(env, std::nullopt);
    auto const cfg = store.effectiveConfig();
    {
        LayoutBookStore layouts(cfg.maxInputs, cfg.activeLayout, path);
        RuntimeModel runtime(cfg);
        Metrics metrics;
        Api api(cfg, store, layouts, runtime, metrics);
        auto const put = [&](int head, std::string const& body) {
            return api.handle(HttpRequest{"PUT", "/api/v1/outputs/" + std::to_string(head), {}, body, {}}).status;
        };
        CHECK(put(1, R"({"start_layout":"nope"})") == 404);
        CHECK(put(1, R"({"start_layout":3})") == 400);
        CHECK(put(1, R"({"start_layout":"3x3"})") == 200);
        CHECK(put(2, R"({"start_layout":"1+7"})") == 200);
        // The wall shows another layout afterwards; that does not move the start layouts.
        CHECK(api.handle(HttpRequest{"POST", "/api/v1/layouts/4x4/activate", {}, {}, {}}).status == 200);
        std::string error;
        auto const outputs = json::parse(api.handle(HttpRequest{"GET", "/api/v1/outputs", {}, {}, {}}).body, error);
        REQUIRE(error.empty());
        CHECK(outputs.get("outputs").get(0).get("layout").get<std::string>() == "4x4");
        CHECK(outputs.get("outputs").get(0).get("start_layout").get<std::string>() == "3x3");
        CHECK(outputs.get("outputs").get(0).get("start_layout_env").is<picojson::null>());
        CHECK(outputs.get("outputs").get(1).get("start_layout").get<std::string>() == "1+7");
        CHECK(put(2, R"({"start_layout":null})") == 200);
        CHECK(api.eventsJson().find(R"("start_layout":null,"start_layout_env":null)") != std::string::npos);
        CHECK(layouts.json().find(R"("start_layouts":{"1":"3x3"})") != std::string::npos);
    }
    // A restart: head 1 starts on its start layout, head 2 (cleared) on the layout it showed last.
    LayoutBookStore again(cfg.maxInputs, cfg.activeLayout, path);
    CHECK(again.startLayout(1, cfg.activeLayout, false) == "3x3");
    CHECK(again.startLayout(2, cfg.activeLayout, false) == "4x4");

    // MV_OUT<h>_LAYOUT, else MV_ACTIVE_LAYOUT, set in the environment pins the start; the file does not.
    ConfigStore pinned({{"NMOS_ENABLE", "false"}, {"MV_OUTPUTS", "2"}, {"MV_ACTIVE_LAYOUT", "2+8"}, {"MV_OUT2_LAYOUT", "1+5"}}, std::nullopt);
    CHECK(pinned.pinnedLayout(1) == "2+8");
    CHECK(pinned.pinnedLayout(2) == "1+5");
    CHECK(again.startLayout(1, "2+8", false, *pinned.pinnedLayout(1)) == "2+8");
    CHECK(again.startLayout(2, "1+5", true, *pinned.pinnedLayout(2)) == "1+5");
    CHECK(again.startLayout(1, "2x2", false, "not-in-book") == "3x3");
    {
        std::ofstream out(dir + "/mv.json");
        out << R"({"MV_ACTIVE_LAYOUT":"2+8"})";
    }
    ConfigStore fromFile({{"NMOS_ENABLE", "false"}}, dir + "/mv.json");
    CHECK_FALSE(fromFile.pinnedLayout(1).has_value());
    CHECK_FALSE(store.pinnedLayout(1).has_value());

    // Deleting a start layout clears it.
    Layout mine;
    mine.name = "mine";
    REQUIRE_FALSE(again.upsert(mine).has_value());
    CHECK(again.setStartLayout(2, std::string("mine")));
    CHECK_FALSE(again.setStartLayout(2, std::string("nope")));
    CHECK(again.startLayoutOf(2) == "mine");
    REQUIRE_FALSE(again.erase("mine").has_value());
    CHECK_FALSE(again.startLayoutOf(2).has_value());
}

TEST_CASE("an activation is not lost to the composer's status report")
{
    std::map<std::string, std::string> env{{"NMOS_ENABLE", "false"}, {"MV_BACKEND", "cpu"}};
    ConfigStore store(env, std::nullopt);
    RuntimeModel runtime(store.effectiveConfig());
    // The composer took its copy of the head before the API changed it.
    auto view = runtime.output(1);
    runtime.setHeadLayout(1, "3x3");
    runtime.setHeadAudio(1, 4, 2);
    view.frames = 10;
    runtime.setOutput(view);
    CHECK(runtime.headLayout(1) == "3x3");
    CHECK(runtime.headAudioFollow(1) == 4);
    CHECK(runtime.output(1).frames == 10);
}

TEST_CASE("history and state directory have a second name; two different values are refused")
{
    std::map<std::string, std::string> env{{"NMOS_ENABLE", "false"}, {"MXL_HISTORY_DURATION_NS", "300000000"}, {"STATE_DIR", "/tmp/state"}};
    auto const cfg = loadConfig(env, {});
    CHECK(cfg.historyNs == 300000000);
    CHECK(cfg.stateDir == "/tmp/state");
    ConfigStore const store(env, std::nullopt);
    CHECK(store.sourceOf("MV_STATE_DIR") == SettingSource::Env);
    CHECK(store.effectiveValue("MV_HISTORY_DURATION_NS") == "300000000");
    env["MV_STATE_DIR"] = "/tmp/state";
    CHECK(loadConfig(env, {}).stateDir == "/tmp/state");
    env["MV_STATE_DIR"] = "/tmp/other";
    CHECK_THROWS_WITH_AS(loadConfig(env, {}), "MV_STATE_DIR and STATE_DIR are two names of one setting and have different values", ConfigError);
    env.erase("MV_STATE_DIR");
    env["MV_HISTORY_DURATION_NS"] = "200000000";
    CHECK_THROWS_AS(loadConfig(env, {}), ConfigError);
}

TEST_CASE("yes/no settings and the log level: anything unknown is refused with the name of the setting")
{
    for (std::string const name : {"MXL_CLEANUP_ON_EXIT", "NMOS_ENABLE", "NMOS_DNS_SD", "WEB_ENABLE", "TSL_ENABLE", "TSL_V31"})
    {
        CAPTURE(name);
        for (auto const* value : {"true", "FALSE", "1", "0", "Yes", "no", "On", "off"})
        {
            CHECK_NOTHROW(loadConfig({{"NMOS_HOST_ADDRESS", "192.0.2.1"}, {name, value}}, {}));
        }
        for (auto const* value : {"", "enabled", "2", "tru"})
        {
            CHECK_THROWS_WITH_AS(loadConfig({{"NMOS_HOST_ADDRESS", "192.0.2.1"}, {name, value}}, {}), doctest::Contains(name.c_str()), ConfigError);
        }
    }
    CHECK_THROWS_WITH_AS(loadConfig({{"NMOS_ENABLE", "false"}, {"LOG_LEVEL", "loud"}}, {}), doctest::Contains("LOG_LEVEL"), ConfigError);
}

TEST_CASE("livez: 503 with the thread that made no pass for 10 s")
{
    ConfigStore store({{"NMOS_ENABLE", "false"}, {"MV_BACKEND", "cpu"}}, std::nullopt);
    auto const cfg = store.effectiveConfig();
    LayoutBookStore layouts(cfg.maxInputs, cfg.activeLayout, "");
    RuntimeModel runtime(cfg);
    Metrics metrics;
    Api api(cfg, store, layouts, runtime, metrics);
    auto const live = [&] { return api.handle(HttpRequest{"GET", "/livez", {}, {}, {}}); };
    auto const now = std::chrono::steady_clock::now();
    CHECK(live().status == 200); // the start: no thread has made a pass yet
    runtime.beat("head 1", now - std::chrono::seconds(9));
    runtime.beat("overlay 1", now);
    CHECK(live().status == 200);
    runtime.beat("head 1", now - std::chrono::seconds(11));
    CHECK(live().status == 503);
    CHECK(live().body == R"({"status":"stale","thread":"head 1"})");
    CHECK(api.handle(HttpRequest{"GET", "/readyz", {}, {}, {}}).body.find(R"("beating":false)") != std::string::npos);
    runtime.beat("head 1");
    CHECK(live().status == 200);
}

TEST_CASE("readyz: output flows, then one registration, which a lost registry does not take back")
{
    std::map<std::string, std::string> env{{"MV_BACKEND", "cpu"}, {"NMOS_REGISTRY_ADDRESS", "192.0.2.1"}, {"MV_OUTPUTS", "2"}};
    ConfigStore store(env, std::nullopt);
    auto const cfg = store.effectiveConfig();
    LayoutBookStore layouts(cfg.maxInputs, cfg.activeLayout, "");
    RuntimeModel runtime(cfg);
    Metrics metrics;
    Api api(cfg, store, layouts, runtime, metrics);
    auto const ready = [&](int status, std::string const& part) {
        auto const response = api.handle(HttpRequest{"GET", "/readyz", {}, {}, {}});
        CAPTURE(response.body);
        CHECK(response.status == status);
        CHECK(response.body.find(part) != std::string::npos);
    };
    runtime.beat("head 1");
    ready(503, R"("output_flows":false,"nmos":false)");
    for (int head = 1; head <= 2; ++head)
    {
        ready(503, R"("output_flows":false)");
        auto view = runtime.output(head);
        view.flowsOpen = true;
        runtime.setOutput(view);
    }
    ready(503, R"("output_flows":true,"nmos":false)");
    runtime.setNmosUp(true);
    ready(200, R"("nmos_registered":true)");
    runtime.setNmosUp(false);
    ready(200, R"("nmos_registered":false)");
    runtime.setTimingTrusted(false);
    ready(200, R"("timing_trusted":false)");
}

TEST_CASE("metrics: a TYPE line per name, whole counters, the +Inf bucket")
{
    Metrics metrics;
    metrics.inc("a_total", {{"head", "1"}}, 12345678);
    metrics.inc("a_total_b_total", {}, 1);
    metrics.inc("a_total", {{"head", "2"}}, 1);
    metrics.set("up", {}, 1);
    metrics.observe("compose_seconds", {{"head", "1"}}, 100);
    auto const text = metrics.render();
    CAPTURE(text);
    CHECK(text.find("# TYPE mxl_multiviewer_a_total counter\nmxl_multiviewer_a_total{head=\"1\"} 12345678\nmxl_multiviewer_a_total{head=\"2\"} 1\n") != std::string::npos);
    CHECK(text.find("# TYPE mxl_multiviewer_up gauge\nmxl_multiviewer_up 1\n") != std::string::npos);
    CHECK(text.find("# TYPE mxl_multiviewer_compose_seconds histogram\n") != std::string::npos);
    CHECK(text.find("mxl_multiviewer_compose_seconds_bucket{le=\"+Inf\",head=\"1\"} 1\n") != std::string::npos);
    std::size_t types = 0;
    for (auto at = text.find("# TYPE"); at != std::string::npos; at = text.find("# TYPE", at + 1))
    {
        ++types;
    }
    CHECK(types == 4);
}

TEST_CASE("a state file that cannot be written keeps its old content")
{
    auto const dir = std::string("/tmp/mv-atomic-test");
    std::system(("rm -rf " + dir + " && mkdir -p " + dir).c_str());
    auto const path = dir + "/state.json";
    CHECK(writeFileAtomic(path, "first"));
    CHECK(writeFileAtomic(path, "second"));
    CHECK(readFile(path) == "second");
    CHECK_FALSE(std::filesystem::exists(path + ".tmp"));
    // /dev/full takes no byte: a full volume.
    std::filesystem::create_symlink("/dev/full", path + ".tmp");
    CHECK_FALSE(writeFileAtomic(path, "third"));
    CHECK(readFile(path) == "second");
}

TEST_CASE("saved settings: bad values are left out, the others count, a pair that needs each other stays")
{
    std::string const dir = "/tmp/mv-saved-test";
    std::filesystem::create_directories(dir);
    for (char const* name : {"/config.json", "/config.json.old", "/settings.json"})
    {
        std::filesystem::remove(dir + name);
    }
    std::ofstream(dir + "/config.json") << R"({"MV_HOLD_MS":"4321"})";
    std::ofstream(dir + "/settings.json")
        << R"({"MV_AUDIO_FOLLOW":"20","MV_MAX_INPUTS":"32","MV_HOLD_MS":"2222","WEB_PORT":"9999","MV_STATE_DIR":"/elsewhere","TSL_TCP_PORT":"x"})";
    ConfigStore store({{"NMOS_ENABLE", "false"}, {"MV_BACKEND", "cpu"}, {"MV_STATE_DIR", dir}}, std::nullopt);
    store.openSaved(dir, [](Config const& config) {
        if (config.webPort == 9999)
        {
            throw ConfigError("WEB_PORT 9999 is in use");
        }
    });
    auto const config = store.effectiveConfig();
    CHECK(config.holdMs == 2222);
    CHECK(config.maxInputs == 32);
    CHECK(config.audioFollow == 20);
    CHECK(config.stateDir == dir);
    CHECK(config.webPort == 8110);
    auto const ignored = store.ignored();
    CHECK(ignored.size() == 3);
    CHECK(ignored.at("WEB_PORT").error == "WEB_PORT 9999 is in use");
    CHECK(ignored.at("TSL_TCP_PORT").value == "x");
    CHECK(ignored.count("MV_STATE_DIR") == 1);
    CHECK(std::filesystem::exists(dir + "/config.json.old"));
    CHECK_FALSE(store.editable("STATE_DIR"));
    // A save keeps the ignored values in the file, except the one it changes.
    CHECK(std::holds_alternative<ConfigStore::UpdateResult>(store.update({{"WEB_PORT", std::nullopt}})));
    std::ifstream in(dir + "/settings.json");
    std::string const text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(text.find("WEB_PORT") == std::string::npos);
    CHECK(text.find("TSL_TCP_PORT") != std::string::npos);
    CHECK(store.ignored().size() == 2);
}

TEST_CASE("saved settings: a start that no saved value can repair leaves out the invalid ones only")
{
    std::string const dir = "/tmp/mv-saved-test2";
    std::filesystem::create_directories(dir);
    std::ofstream(dir + "/settings.json") << R"({"MV_HOLD_MS":"2222","MV_OVERLAY_HZ":"x"})";
    ConfigStore store({{"NMOS_ENABLE", "false"}, {"WEB_PORT", "9999"}, {"MV_STATE_DIR", dir}}, std::nullopt);
    store.openSaved(dir, [](Config const&) { throw ConfigError("WEB_PORT 9999 is in use"); });
    CHECK(store.effectiveConfig().holdMs == 2222);
    CHECK(store.ignored().size() == 1);
    CHECK(store.ignored().count("MV_OVERLAY_HZ") == 1);
}

TEST_CASE("the registry is a host name or an address")
{
    for (char const* good : {"", "registry.example.com", "192.0.2.1", "[2001:db8::1]", "2001:db8::1", "my_registry"})
    {
        CAPTURE(good);
        CHECK_NOTHROW((void)loadConfig({{"NMOS_REGISTRY_ADDRESS", good}}, {}));
    }
    for (char const* bad : {"/proc/x", "{}", "192.0.2.1 "})
    {
        CAPTURE(bad);
        CHECK_THROWS_AS((void)loadConfig({{"NMOS_REGISTRY_ADDRESS", bad}}, {}), ConfigError);
        CHECK_NOTHROW((void)loadConfig({{"NMOS_REGISTRY_ADDRESS", bad}, {"NMOS_ENABLE", "false"}}, {}));
    }
}

TEST_CASE("a bad value in MV_CONFIG_FILE names the file")
{
    std::string const path = "/tmp/mv-config-file-test.json";
    std::ofstream(path) << R"({"MV_AUDIO_FOLLOW":"8"})";
    ConfigStore const store({{"MV_CONFIG_FILE", path}, {"MV_MAX_INPUTS", "4"}, {"NMOS_ENABLE", "false"}}, std::nullopt);
    std::string error;
    try
    {
        (void)store.effectiveConfig();
    }
    catch (ConfigError const& ex)
    {
        error = ex.what();
    }
    CHECK(error.find("MV_AUDIO_FOLLOW") != std::string::npos);
    CHECK(error.find(path) != std::string::npos);
}

TEST_CASE("an import names the pictures that are not here; /widgets only takes GET")
{
    auto const dir = std::string("/tmp/mv-import-test");
    std::system(("rm -rf " + dir + " && mkdir -p " + dir).c_str());
    ConfigStore store({{"NMOS_ENABLE", "false"}, {"MV_BACKEND", "cpu"}, {"MV_STATE_DIR", dir}}, dir + "/config.json");
    auto const cfg = store.effectiveConfig();
    LayoutBookStore layouts(cfg.maxInputs, cfg.activeLayout, "");
    RuntimeModel runtime(cfg);
    Metrics metrics;
    ImageStore images(dir + "/images");
    Api api(cfg, store, layouts, runtime, metrics);
    api.setImages(images);
    auto const layout = R"({"version":1,"name":"logo","tiles":[{"id":"i","content":"image","image_file":"logo.png","rect":{"x":0,"y":0,"w":1,"h":1}}]})";
    REQUIRE(api.handle(HttpRequest{"PUT", "/api/v1/layouts/logo", {}, layout, {}}).status == 200);
    auto const document = api.handle(HttpRequest{"GET", "/api/v1/config/export", {}, {}, {}}).body;
    auto const imported = api.handle(HttpRequest{"POST", "/api/v1/config/import", {}, document, {}});
    CAPTURE(imported.body);
    CHECK(imported.status == 200);
    CHECK(imported.body.find(R"("missing_images":["logo.png"])") != std::string::npos);

    auto const refused = api.handle(HttpRequest{"POST", "/widgets", {}, "{}", {}});
    CHECK(refused.status == 405);
    CHECK(refused.headers == std::vector<std::pair<std::string, std::string>>{{"Allow", "GET"}});
}

TEST_CASE("uuid v5 ids")
{
    auto const ids = makeNmosIds("test-seed");
    CHECK(ids.node == "3c023964-57f2-59f1-b597-e33a48ebb58a");
    CHECK(ids.device == "ccf75a52-bf29-5a09-94cb-4b3b599218cc");
    CHECK(ids.domain == "3e896ea1-6698-57a5-9725-a88effb5c00c");
    CHECK(ids.videoReceiver(1) == "9ae8cfc1-92db-5ab1-a639-1fafcd7cb218");
    CHECK(ids.videoFlow(1, "1920x1080p50") == "ad33f609-8455-58ef-9f6c-7023af632082");
    CHECK(ids.videoReceiver(1) != ids.audioReceiver(1));
    CHECK(isUuid(ids.node));
    CHECK_FALSE(isUuid("not-a-uuid"));
    CHECK(canonicalUuid("AAAAAAAA-AAAA-4AAA-8AAA-AAAAAAAAAAAA") == "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa");
    CHECK(canonicalUuid("not-a-uuid") == "not-a-uuid");
}

TEST_CASE("tai index rounding matches MXL")
{
    CHECK(timestampToIndex(30000, 1001, 0) == 0);
    auto const second = (1001ull * 1000000000ull + 30000ull / 2ull) / 30000ull;
    CHECK(timestampToIndex(30000, 1001, second) == 1);
    CHECK(indexToTimestamp(30000, 1001, 0) == 0);
    CHECK(indexToTimestamp(30000, 1001, 1) == second);
    CHECK(timestampToIndex(50, 1, indexToTimestamp(50, 1, 123456)) == 123456);
    CHECK(timestampToIndex(0, 1, 10) == UINT64_MAX);
}

TEST_CASE("very deep JSON is refused, not parsed")
{
    auto const repeat = [](std::string const& part, int n) {
        std::string out;
        for (int i = 0; i < n; ++i)
        {
            out += part;
        }
        return out;
    };
    auto const accepted = [](std::string const& text) {
        std::string error;
        json::parse(text, error);
        return error.empty();
    };
    CHECK(accepted(repeat("[", 64) + repeat("]", 64)));
    CHECK_FALSE(accepted(repeat("[", 65) + repeat("]", 65)));
    CHECK_FALSE(accepted(repeat("[", 100000)));
    CHECK_FALSE(accepted(repeat("{\"a\":", 60000)));
    // Brackets one after the other, and inside a string (also after an escaped quote), do not count.
    CHECK(accepted("[" + repeat("[],", 1000) + "{}]"));
    CHECK(accepted("{\"a\":\"\\\"" + repeat("[{", 1000) + "\\\\\"}"));
}

TEST_CASE("domain scan keeps mirror domains and ignores unknown fields")
{
    auto const root = std::string("/tmp/mv-domain-scan");
    std::system(("rm -rf " + root + " && mkdir -p " + root + "/cam " + root + "/mirror-abc " + root + "/not-a-domain").c_str());
    {
        std::ofstream out(root + "/cam/domain_def.json");
        out << "{\"id\":\"11111111-1111-1111-1111-111111111111\",\"label\":\"Cam\",\"extra\":true}";
    }
    {
        std::ofstream out(root + "/mirror-abc/domain_def.json");
        out << "{\"id\":\"22222222-2222-2222-2222-222222222222\",\"label\":\"mirror\",\"x-mxl-fabrics-agent\":{\"mirror\":true,\"source_host_id\":\"a\"}}";
    }
    auto const domains = scanDomains(root);
    REQUIRE(domains.size() == 2);
    auto const mirror = resolveDomain(root, "22222222-2222-2222-2222-222222222222");
    REQUIRE(mirror.has_value());
    CHECK(mirror->mirror);
    CHECK(mirror->path.find("mirror-abc") != std::string::npos);
    auto const local = resolveDomain(root, "11111111-1111-1111-1111-111111111111");
    REQUIRE(local.has_value());
    CHECK_FALSE(local->mirror);
    CHECK(local->label == "Cam");
    CHECK_FALSE(resolveDomain(root, "missing").has_value());
}

TEST_CASE("a mirror with the id of its origin: the domain that has the flow wins")
{
    auto const root = std::string("/tmp/mv-domain-same-id");
    std::system(("rm -rf " + root + " && mkdir -p " + root + "/a-mirror " + root + "/b-origin " + root + "/c-mirror").c_str());
    std::string const id = "11111111-1111-1111-1111-111111111111";
    std::string const flow = "33333333-3333-3333-3333-333333333333";
    std::ofstream(root + "/b-origin/domain_def.json") << "{\"id\":\"" << id << "\"}";
    for (auto const* mirror : {"/a-mirror", "/c-mirror"})
    {
        std::ofstream(root + mirror + "/domain_def.json") << "{\"id\":\"" << id << "\",\"x-mxl-fabrics-agent\":{\"mirror\":true}}";
    }
    // No domain has the flow yet: the original.
    CHECK(resolveDomain(root, id, flow)->path == root + "/b-origin");
    std::filesystem::create_directories(root + "/c-mirror/" + flow + ".mxl-flow");
    CHECK(resolveDomain(root, id, flow)->path == root + "/c-mirror");
    std::filesystem::create_directories(root + "/b-origin/" + flow + ".mxl-flow");
    CHECK(resolveDomain(root, id, flow)->path == root + "/b-origin");
    // The reader found the flow alive in the mirror; that only counts while the flow is there.
    CHECK(resolveDomain(root, id, flow, flowDir(root + "/c-mirror", flow))->path == root + "/c-mirror");
    CHECK(resolveDomain(root, id, flow, flowDir(root + "/a-mirror", flow))->path == root + "/b-origin");
    // The shared scan: a new domain, and one that is gone, count at once.
    DomainScan scan(root);
    CHECK(scan.resolve(id, flow, {})->path == root + "/b-origin");
    std::string const other = "22222222-2222-2222-2222-222222222222";
    CHECK_FALSE(scan.resolve(other, flow, {}).has_value());
    std::filesystem::create_directories(root + "/d-new");
    std::ofstream(root + "/d-new/domain_def.json") << "{\"id\":\"" << other << "\"}";
    CHECK(scan.resolve(other, flow, {})->path == root + "/d-new");
    std::filesystem::rename(root + "/d-new", root + "/e-moved");
    CHECK(scan.resolve(other, flow, {})->path == root + "/e-moved");
}
