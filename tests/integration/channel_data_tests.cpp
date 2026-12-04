#include "../fixtures/l4d2_packets.h"
#include "steam/channel_data.h"
#include "steam/probe_route.h"
#include "steam/room.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <iostream>
using namespace lobbyscreening;
namespace {
std::uint64_t now_ms = 100;
std::uint64_t clock_now() { return now_ms; }
bool profile(L4d2JoinProfile &p, std::string &error) {
  p = {2243, 0, "00000000"};
  error.clear();
  return true;
}
template <class T> T api(HMODULE m, const char *name) {
  auto f = reinterpret_cast<T>(GetProcAddress(m, name));
  assert(f);
  return f;
}
} // namespace
int wmain(int argc, wchar_t **argv) {
  assert(argc == 2);
  const auto module = LoadLibraryW(argv[1]);
  assert(module);
  const auto pump = api<void(__cdecl *)()>(module, "FakeSteamPump");
  const auto joins = api<int(__cdecl *)()>(module, "FakeSteamJoinCalls");
  const auto joined =
      api<std::uint64_t(__cdecl *)()>(module, "FakeSteamLabJoinedLobby");
  const auto leaves = api<int(__cdecl *)()>(module, "FakeSteamLeaveCalls");
  const auto reads = api<int(__cdecl *)(int)>(module, "FakeSteamLabReadCount");
  const auto owner = api<void(__cdecl *)(bool)>(module, "FakeSteamOtherOwner");
  const auto auto_reply =
      api<void(__cdecl *)(int)>(module, "FakeSteamLabAutoReply");
  const auto strict =
      api<void(__cdecl *)(bool)>(module, "FakeSteamLabStrictChatScope");
  const auto response =
      api<void(__cdecl *)(unsigned)>(module, "FakeSteamJoinResponse");
  const auto chat =
      api<void(__cdecl *)(std::uint64_t, std::uint64_t, const void *, int)>(
          module, "FakeSteamLabChat");
  owner(true);
  strict(true);
  ChannelDataService service(clock_now);
  service.set_profile_reader(profile);
  RoomController room;
  std::string error;
  assert(room.listen(error));
  const auto read_counts = [&] {
    return std::array<int, 4>{reads(0), reads(1), reads(2), reads(3)};
  };
  const auto before = read_counts();
  const auto step = [&] {
    now_ms += 10;
    pump();
    room.tick();
    service.tick({});
  };
  const auto finish = [&] {
    for (int i = 0; i < 20 && service.working(); ++i)
      step();
    assert(!service.busy());
  };
  constexpr std::uint64_t id = 109775241300000123ULL;
  service.restart(true);
  service.candidates({id, id, id + 1});
  assert(service.total() == 2);
  const auto initial = joins();
  service.tick({false, false, true, true});
  assert(joins() == initial);
  service.tick({});
  assert(joins() == initial + 1 && !room.lobby());
  // Stopping only the search does not touch this independent service.
  Controller search(clock_now);
  SearchOptions options;
  options.mode = "coop";
  options.state = "lobby";
  assert(search.start(false, options));
  search.stop();
  auto_reply(1);
  finish();
  if (service.received() != 2 || joined() || room.lobby())
    std::cerr << "received=" << service.received()
              << " failed=" << service.failed() << " joined=" << joined()
              << " room=" << room.lobby() << " status=" << service.status()
              << "\n";
  assert(service.received() == 2 && !joined() && !room.lobby());
  assert(service.data(id)->endpoint == ServerEndpoint({0xc6336408, 27015}));
  assert(!service.data(id)->players && !service.data(id)->slots &&
         service.data(id)->members.empty());
  auto_reply(3);
  service.candidates({id, id + 1, id + 2});
  finish();
  assert(service.received() == 3 && joins() == initial + 3);
  const auto *member_data = service.data(id + 2);
  assert(member_data->players == 3 && member_data->slots == 4 &&
         member_data->members.size() == 3);
  assert(member_data->members[0].name == "Fixture Alice" &&
         member_data->members[0].steam_id == 76561198000000042ULL);
  assert(member_data->members[1].name == "Fixture Shared" &&
         member_data->members[1].steam_id == 76561198000000044ULL);
  assert(member_data->members[2].name == "Fixture Bob" &&
         !member_data->timestamp.empty());
  // Restart while JoinLobby is pending: late success leaves before new join.
  auto_reply(0);
  service.restart(true);
  service.candidates({id});
  service.tick({});
  const auto pending = joins(), left = leaves();
  service.restart(true);
  service.candidates({id + 3});
  service.tick({});
  assert(joins() == pending);
  step();
  assert(leaves() == left + 1 && joins() == pending + 1 && !service.data(id));
  step();
  auto packet = lab_fixtures::waiting_reply();
  chat(id + 3, 76561198000000001ULL, packet.data(),
       static_cast<int>(packet.size()));
  service.tick({});
  assert(service.received() == 1 && service.data(id + 3)->received &&
         !service.data(id + 3)->endpoint.valid());
  service.candidates({id + 4, id + 5});
  service.tick({});
  const auto stopped = joins();
  service.stop();
  step();
  service.candidates({id + 6});
  step();
  assert(joins() == stopped && !service.armed() && !joined());
  auto_reply(2);
  service.restart(true);
  service.candidates({id});
  finish();
  assert(!service.received() && service.failed() == 1);
  response(4);
  service.restart(true);
  service.candidates({id, id + 1});
  finish();
  assert(service.failed() == 2 && !service.busy());
  response(1);
  auto_reply(0);
  service.restart(true);
  service.candidates({id});
  service.tick({});
  step();
  now_ms += 5001;
  service.tick({});
  assert(service.failed() == 1 && !joined());
  // Catalog-scale results outlive the probe's 128 / 4096 entry caches.
  auto_reply(1);
  service.restart(true);
  std::vector<std::uint64_t> ids;
  for (std::uint64_t i = 0; i < 4105; ++i)
    ids.push_back(id + 10000 + i);
  service.candidates(ids);
  for (int i = 0; i < 9000 && service.working(); ++i)
    step();
  assert(service.received() == ids.size() &&
         service.data(ids.front())->received &&
         service.data(ids.back())->received);
  // Search metadata was not requested by the transport. The separately
  // created Controller never issued a batch in this test.
  assert(read_counts() == before && !joined());
  service.restart(true);
  auto_reply(0);
  service.candidates({id, id + 1});
  service.tick({});
  const auto resume_joins = joins();
  service.stop();
  service.resume({id, id + 1});
  service.tick({});
  assert(joins() == resume_joins && service.received() == 0);
  auto_reply(3);
  finish();
  assert(service.received() == 2 && service.total() == 2 && !service.failed());
  service.stop();
  service.resume({id, id + 1});
  finish();
  assert(joins() == resume_joins + 2 && service.received() == 2);
  service.stop();
  assert(!service.refresh_server(id, {false, true, false, true}, error) &&
         !service.fetching());
  const auto valid_before_refresh = *service.data(id);
  auto_reply(2);
  assert(service.refresh_server(id, {}, error));
  service.tick({});
  assert(service.refreshing_server(id) &&
         !service.refresh_server(id, {}, error));
  finish();
  assert(service.received() == 2 && service.failed() == 0 &&
         service.total() == 2 && !service.armed());
  assert(service.data(id)->received &&
         service.data(id)->endpoint == valid_before_refresh.endpoint &&
         service.data(id)->fields == valid_before_refresh.fields &&
         service.data(id)->timestamp == valid_before_refresh.timestamp);
  assert(service.take_server_refresh() && !service.take_server_refresh());
  assert(service.refresh_server(id, {}, error));
  finish();
  assert(service.received() == 2 && service.failed() == 0);
  // A reply timeout is a failed refresh, not evidence that earlier data
  // vanished.
  auto_reply(0);
  assert(service.refresh_server(id, {}, error));
  service.tick({});
  step();
  now_ms += 5001;
  service.tick({});
  assert(!service.busy() && service.data(id)->received &&
         service.received() == 2 && !service.failed());
  auto_reply(3);
  assert(service.refresh_server(id, {}, error));
  finish();
  assert(service.received() == 2 && !service.failed() && service.total() == 2);
  assert(service.data(id)->refresh_error.empty());
  // All retry causes share one five-second deadline and retain membership.
  const auto delayed_owner =
      api<void(__cdecl *)(int)>(module, "FakeSteamLabOwnerDelayed");
  const auto dropped_replies =
      api<void(__cdecl *)(int)>(module, "FakeSteamLabDropReplies");
  const auto rejected_sends =
      api<void(__cdecl *)(int)>(module, "FakeSteamLabRejectSends");
  for (const auto fault : {delayed_owner, dropped_replies, rejected_sends}) {
    service.stop();
    fault(1);
    const auto before_retry = service.data(id)->revision;
    const auto joins_before_retry = joins();
    assert(service.refresh_server(id, {}, error));
    service.tick({});
    step();
    assert(service.busy() && service.data(id)->received);
    now_ms += 999;
    service.tick({});
    assert(service.busy() && service.data(id)->revision == before_retry);
    ++now_ms;
    service.tick({});
    step();
    assert(!service.busy() && service.data(id)->revision > before_retry &&
           service.data(id)->refresh_error.empty());
    assert(joins() == joins_before_retry + 1 && service.received() == 2 &&
           !service.failed() && !joined());
  }
  service.stop();
  auto_reply(0);
  assert(service.refresh_server(id, {}, error));
  service.tick({});
  step();
  for (int i = 0; i < 4; ++i) {
    now_ms += 1000;
    service.tick({});
    assert(service.busy());
  }
  now_ms += 999;
  service.tick({});
  assert(service.busy());
  ++now_ms;
  service.tick({});
  assert(!service.busy() && service.data(id)->received &&
         !service.data(id)->refresh_error.empty());
  // Only a fresh valid reply replaces the snapshot, including its endpoint.
  assert(service.refresh_server(id, {}, error));
  service.tick({});
  step();
  auto changed = lab_fixtures::reply_with_members();
  const std::string old_endpoint = "198.51.100.8:27015",
                    new_endpoint = "198.51.100.9:27016";
  auto endpoint_at = std::search(changed.begin(), changed.end(),
                                 old_endpoint.begin(), old_endpoint.end());
  assert(endpoint_at != changed.end());
  std::copy(new_endpoint.begin(), new_endpoint.end(), endpoint_at);
  chat(id, 76561198000000001ULL, changed.data(),
       static_cast<int>(changed.size()));
  service.tick({});
  assert(!service.busy() &&
         service.data(id)->endpoint == ServerEndpoint({0xc6336409, 27016}) &&
         service.data(id)->refresh_error.empty());
  assert(service.received() == 2 && !service.failed());
  // An accepted lobby reply with no published address is still authoritative.
  assert(service.refresh_server(id, {}, error));
  service.tick({});
  step();
  const auto waiting = lab_fixtures::waiting_reply();
  chat(id, 76561198000000001ULL, waiting.data(),
       static_cast<int>(waiting.size()));
  service.tick({});
  assert(service.data(id)->received && !service.data(id)->endpoint.valid() &&
         service.data(id)->refresh_error.empty());
  auto_reply(3);
  service.stop();
  const auto metadata_joins = joins(), metadata_requests = reads(0);
  assert(service.refresh_lobby(id, error) && service.refreshing_lobby());
  assert(!service.refresh_lobby(id + 1, error));
  step();
  auto lobby_refresh = service.take_lobby_refresh();
  assert(lobby_refresh && lobby_refresh->id == id && lobby_refresh->lobby &&
         !service.take_lobby_refresh());
  assert(joins() == metadata_joins && reads(0) == metadata_requests + 1 &&
         !service.armed());
  const auto data_response =
      api<void(__cdecl *)(int)>(module, "FakeSteamDataResponse");
  data_response(0);
  assert(service.refresh_lobby(id, error));
  step();
  lobby_refresh = service.take_lobby_refresh();
  assert(lobby_refresh && !lobby_refresh->lobby);
  data_response(1);
  assert(service.refresh_lobby(id, error));
  assert(service.refresh_server(id, {}, error));
  finish();
  lobby_refresh = service.take_lobby_refresh();
  assert(lobby_refresh && lobby_refresh->lobby && service.received() == 2 &&
         !joined());
  assert(service.refresh_lobby(id, error));
  service.clear();
  step();
  assert(!service.take_lobby_refresh() && !service.data(id) &&
         !service.working());
  assert(service.refresh_lobby(id, error));
  now_ms += 20001;
  service.tick({});
  lobby_refresh = service.take_lobby_refresh();
  assert(lobby_refresh && !lobby_refresh->lobby && !service.refreshing_lobby());
  step();
  assert(!service.take_lobby_refresh());
  data_response(-1);
  std::cout << "Channel sequential acquisition, cancellation, isolation, "
               "continuous discovery and 4105 cached "
               "replies passed\n";
}
