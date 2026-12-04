#include "core/type_filter.h"
#include "storage/json_config.h"
#include "storage/config.h"
#include <cassert>
#include <iostream>
using namespace lobbyscreening;
int main() {
    FilterFields fields = {{"Game:mode", "coop"},
                           {"Members:numPlayers", "4"},
                           {"Game:45c", "yes"},
                           {"Settings/Server/adronline", "198.51.100.8:27015"},
                           {"bad_number", "oops"}};
    FilterExpression e;
    for (const char *expression :
         {"Game.mode == \"coop\"", "if (Members.numPlayers >= 4 && !(Game.mode == \"versus\"))",
          "true || false && false",
          "contains(Settings.Server.adronline, \"27015\") && starts_with(Game.mode, \"co\") && ends_with(Game.mode, "
          "\"op\")",
          "Game.<45c> == \"yes\"", "exists(Game.mode) && !exists(Game.absent)", "GAME.MODE == \"coop\""}) {
        assert(e.compile(expression));
        assert(e.evaluate(fields) == FilterTruth::True);
    }
    assert(e.compile("Game.mode == \"Coop\"") && e.evaluate(fields) == FilterTruth::False);
    assert(e.compile("absent > 2") && e.evaluate(fields) == FilterTruth::Unknown);
    assert(e.compile("bad_number > 2") && e.evaluate(fields) == FilterTruth::Unknown);
    assert(e.compile("!exists(Game.mode)") && e.evaluate(fields, false) == FilterTruth::Unknown);
    assert(e.compile("false && missing == 0") && e.evaluate(fields) == FilterTruth::False);
    assert(e.compile("true || missing == 0") && e.evaluate(fields) == FilterTruth::True);
    for (const char *expression : {"", "Game.mode = 1", "if (true) connect()", "unknown(Game.mode)",
                                   "contains(Game.mode)", "Game.45c == 1", "Game.mode == \"unterminated", "a + b"})
        assert(!e.compile(expression) && !e.error().empty());
    assert(!e.compile(std::string(40, '(') + "true" + std::string(40, ')')));
    TypedFilterSet rules;
    Lobby lobby;
    lobby.metadata = fields;
    std::vector<TypedFilterRule> input = {{FilterType::Ip, true, "198.51.100.8:27015"},
                                          {FilterType::Metadata, true, "Game.mode == \"coop\""},
                                          {FilterType::JoinData, true, "Settings.Server.adronline != \"\""}};
    assert(rules.configure(true, input));
    const auto revision = rules.revision();
    assert(!rules.configure(true, input) && rules.revision() == revision);
    assert(rules.accepts(lobby, nullptr, 0, 0)); // Missing join data does not stop acquisition.
    assert(!rules.accepts(lobby, &fields, 0xc6336408, 27015));
    assert(rules.exclusion_reason(lobby,&fields,0xc6336408,27015)=="命中 IP 排除规则：198.51.100.8:27015");
    assert(rules.accepts(lobby, &fields, 0xc6336408, 27016));
    input[0].text = "198.51.100.8";
    rules.configure(true, input);
    assert(!rules.accepts(lobby, &fields, 0xc6336408, 27016));
    input[0].enabled = false;
    input.push_back({FilterType::Metadata, true, "Members.numPlayers < 4"});
    rules.configure(true, input);
    assert(!rules.accepts(lobby, nullptr, 0, 0));
    assert(rules.exclusion_reason(lobby,nullptr,0,0).find("大厅元数据")!=std::string::npos);
    input.back().text = "invalid =";
    rules.configure(true, input);
    assert(rules.accepts(lobby, nullptr, 0, 0)); // Invalid drafts do not exclude.
    rules.configure(false, input);
    assert(rules.accepts(lobby, &fields, 0xc6336408, 27015));
    FilterConfig config, loaded;
    config.fetch_server_data = config.hide_without_server_data = config.type_filters_enabled = true;
    config.type_filters = input;
    std::string error;
    assert(parse_config_json(config_json(config), loaded, error, nullptr));
    assert(same_filter_config(config, loaded));
    assert(parse_config_json("{\"schema\":1,\"type\":\"screening\",\"search\":{}}", loaded, error, nullptr));
    assert(!loaded.fetch_server_data && !loaded.hide_without_server_data && !loaded.type_filters_enabled &&
           loaded.type_filters.empty());
    AppSettings settings, restored;
    settings.channel_details_ratio = .58f;
    assert(parse_config_json(config_json(settings), restored, error));
    assert(restored.channel_details_ratio == settings.channel_details_ratio);
    std::cout << "Typed expressions, missing values, exclusion, compile cache and JSON compatibility passed\n";
}
