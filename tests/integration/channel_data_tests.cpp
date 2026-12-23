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
  assert(service.data(id)->has_current_address());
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
  // A new explicit channel search keeps valid snapshots, including member
  // data, while cancelling only the previous queue and late admission.
  const auto remembered_members = *member_data;
  const auto retained_joins = joins();
  service.restart(false, true);
  service.candidates({id, id + 1, id + 2});
  service.tick({});
  assert(joins() == retained_joins && service.received() == 3 &&
         service.total() == 3);
  assert(service.data(id + 2)->revision == remembered_members.revision &&
         service.data(id + 2)->timestamp == remembered_members.timestamp &&
         service.data(id + 2)->members.size() == 3);
  auto_reply(0);
  service.restart(true, true);
  service.candidates({id + 2, id + 3});
  service.tick({});
  assert(joins() == retained_joins + 1);
  const auto retained_leaves = leaves();
  service.restart(true, true);
  service.candidates({id + 4});
  service.tick({});
  assert(joins() == retained_joins + 1 && service.data(id + 2)->received);
  step();
  assert(leaves() == retained_leaves + 1 && joins() == retained_joins + 2);
  auto_reply(1);
  finish();
  assert(service.received() == 4 && service.total() == 5 &&
         !service.data(id + 3));
  assert(service.data(id + 2)->timestamp == remembered_members.timestamp &&
         service.data(id + 4)->received);
  service.clear();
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
  assert(!service.data(id)->has_current_address());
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
  assert(service.data(id)->has_current_address());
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
  assert(!service.data(id)->has_current_address());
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
  // Incomplete first-pass results keep the service active. Each subsequent
  // attempt refreshes metadata before joining and only repeats failed IDs.
  service.restart(true);
  auto_reply(2);
  data_response(1);
  service.candidates({id, id + 1});
  finish();
  assert(service.failed() == 2 && service.fetching() && !service.busy());
  assert(!service.data(id)->refresh_error.empty());
  const auto round_joins = joins(), round_reads = reads(0);
  now_ms += 1000;
  service.tick({});
  assert(reads(0) == round_reads + 1 && joins() == round_joins &&
         service.busy());
  auto_reply(3);
  finish();
  assert(service.received() == 2 && !service.failed() && !service.fetching());
  assert(joins() == round_joins + 2 && reads(0) == round_reads + 2);
  assert(service.data(id)->refresh_error.empty() &&
         service.data(id + 1)->members.size() == 3);

  // Two failed attempts exhaust this round. Candidate refreshes and idle
  // ticking must not repeatedly fetch the last one or two lobbies.
  service.restart(true);
  auto_reply(2);
  service.candidates({id});
  finish();
  const auto repeated_reads = reads(0), repeated_joins = joins();
  now_ms += 1000;
  service.tick({});
  finish();
  assert(service.attempt_limit() == 2 && service.failed() == 1 &&
         !service.fetching() && !service.excluded(id));
  assert(reads(0) == repeated_reads + 1 && joins() == repeated_joins + 1);
  for (int round = 0; round < 6; ++round) {
    service.candidates({id});
    now_ms += 1000;
    service.tick({});
    finish();
    assert(service.failed() == 1 && !service.fetching());
    assert(reads(0) == repeated_reads + 1 && joins() == repeated_joins + 1);
  }
  // An explicit resume grants a fresh budget; a valid reply stops retries.
  service.stop();
  service.resume({id});
  auto_reply(0);
  service.tick({});
  step();
  step();
  for (int i = 0; i < 10 && joined() != id; ++i)
    step();
  assert(joined() == id);
  const auto no_address = lab_fixtures::waiting_reply();
  chat(id, 76561198000000001ULL, no_address.data(),
       static_cast<int>(no_address.size()));
  service.tick({});
  assert(service.received() == 1 && !service.fetching() &&
         !service.data(id)->endpoint.valid());

  // A negative data reply excludes this inaccessible lobby without joining it
  // again. A newly observed Steam search can make it eligible later.
  service.restart(true);
  auto_reply(2);
  Catalog retry_catalog;
  Batch found;
  found.status = "success";
  found.timestamp = "2026-12-04T12:00:00Z";
  Lobby known;
  known.id = id;
  found.lobbies = {known};
  retry_catalog.merge(found);
  service.retain(retry_catalog);
  service.candidates({id});
  finish();
  const auto missing_joins = joins();
  data_response(0);
  now_ms += 1000;
  service.tick({});
  step();
  assert(service.excluded(id) && !service.fetching() && !service.total() &&
         !service.failed());
  assert(joins() == missing_joins && !service.data(id)->refresh_error.empty());
  retry_catalog.merge(found);
  service.retain(retry_catalog);
  assert(!service.excluded(id));
  auto_reply(1);
  service.candidates({id});
  finish();
  assert(!service.received() && !service.fetching() &&
         joins() == missing_joins);
  service.restart(true, true);
  service.candidates({id});
  finish();
  assert(service.received() == 1 && !service.fetching());

  // A metadata timeout consumes the last retry slot without excluding the
  // lobby. Its late callback cannot restart admission or refill the budget.
  service.restart(true);
  auto_reply(2);
  data_response(1);
  service.candidates({id});
  finish();
  const auto timeout_joins = joins();
  now_ms += 1000;
  service.tick({});
  now_ms += 20001;
  service.tick({});
  assert(!service.excluded(id) && !service.fetching() && !service.busy() &&
         joins() == timeout_joins);
  step(); // Deliver the timed-out request after it was retired.
  now_ms += 1000;
  service.tick({});
  assert(!service.busy() && !service.fetching());
  service.stop();
  step();
  assert(!service.working() && joins() == timeout_joins && !joined());
  // Refreshing may change the local filter result. Removing this candidate
  // after the metadata reply must prevent its otherwise-confirmed retry join.
  service.restart(true);
  service.candidates({id});
  finish();
  const auto filtered_joins = joins();
  now_ms += 1000;
  service.tick({});
  step();
  assert(service.take_lobby_refresh() && joins() == filtered_joins);
  service.candidates({});
  service.tick({});
  assert(!service.fetching() && joins() == filtered_joins);
  // A retry may confirm metadata while a native connection appears, but it
  // must wait for the connection to leave before sending JoinLobby.
  service.restart(true);
  service.candidates({id});
  finish();
  now_ms += 1000;
  service.tick({});
  pump();
  service.tick({false, true, false, true});
  assert(service.busy() && joins() == filtered_joins + 1);
  auto_reply(1);
  finish();
  assert(service.received() == 1 && !service.fetching());
  // Steam's explicit DoesntExist admission response is also definitive.
  service.restart(true);
  response(2);
  service.candidates({id});
  finish();
  assert(service.excluded(id) && !service.working() && !service.total());
  response(1);
  service.clear();
  {
    ChannelDataService bounded(clock_now);
    bounded.set_profile_reader(profile);
    const auto consume = [&] {
      now_ms += 1000;
      pump();
      bounded.tick({});
    };
    response(15);
    const auto before_bounded = joins();
    bounded.restart(true);
    bounded.candidates({id, id + 1});
    for (int i = 0; i < 20; ++i) {
      bounded.candidates({id, id + 1});
      consume();
    }
    assert(joins() == before_bounded + 4 && !bounded.fetching() &&
           bounded.consecutive_rate_limits() == 4 &&
           !bounded.cooldown_remaining_ms());
    // Increasing the setting grants only the extra slot to each lobby.
    bounded.set_attempt_limit(3);
    for (int i = 0; i < 20; ++i)
      consume();
    assert(joins() == before_bounded + 6 && !bounded.fetching());
    // New searches keep cached rows but reset per-round attempt budgets.
    bounded.restart(true, true);
    bounded.candidates({id, id + 1, id + 2});
    const auto before_new_round = joins();
    for (int i = 0; i < 35; ++i)
      consume();
    assert(joins() == before_new_round + 9 && !bounded.fetching());
    // A new manual refresh is also bounded, even if every result is 15.
    bounded.set_attempt_limit(2);
    assert(bounded.refresh_server(id, {}, error));
    const auto before_manual = joins();
    for (int i = 0; i < 10; ++i)
      consume();
    const auto exhausted = bounded.take_server_refresh();
    assert(joins() == before_manual + 2 && !bounded.fetching() && exhausted &&
           !exhausted->success);
    bounded.stop();
    response(1);
    bounded.set_attempt_limit(1);
    bounded.restart(true);
    bounded.candidates({id, id + 1});
    auto_reply(2);
    const auto before_single = joins();
    for (int i = 0; i < 10; ++i) {
      bounded.candidates({id, id + 1});
      consume();
    }
    assert(joins() == before_single + 2 && !bounded.fetching() &&
           bounded.failed() == 2);
    bounded.stop();
  }
  {
    ChannelDataService counted(clock_now);
    counted.set_profile_reader(profile);
    counted.set_attempt_limit(100);
    assert(counted.rate_limit_threshold() == 50);
    const auto consume = [&] {
      now_ms += 10;
      pump();
      counted.tick({});
    };
    response(15);
    assert(counted.refresh_server(id, {}, error));
    counted.tick({});
    for (unsigned i = 1; i < 50; ++i) {
      consume();
      assert(counted.consecutive_rate_limits() == i &&
             !counted.cooldown_remaining_ms());
    }
    // Even an unsuccessful non-15 response breaks the consecutive streak.
    response(4);
    consume();
    assert(!counted.consecutive_rate_limits() &&
           !counted.cooldown_remaining_ms() && !counted.busy());
    response(15);
    assert(counted.refresh_server(id, {}, error));
    counted.tick({});
    for (unsigned i = 1; i < 50; ++i) {
      consume();
      assert(counted.consecutive_rate_limits() == i &&
             !counted.cooldown_remaining_ms());
    }
    consume();
    assert(counted.cooldown_remaining_ms() > 29000 &&
           !counted.consecutive_rate_limits());
    counted.stop();
  }
  {
    ChannelDataService counted(clock_now);
    counted.set_profile_reader(profile);
    counted.set_attempt_limit(100);
    counted.set_rate_limit_threshold(3);
    const auto consume = [&] {
      now_ms += 10;
      pump();
      counted.tick({});
    };
    response(15);
    auto_reply(0);
    assert(counted.refresh_server(id, {}, error));
    counted.tick({});
    consume();
    consume();
    assert(counted.consecutive_rate_limits() == 2 &&
           !counted.cooldown_remaining_ms());
    // Admission success resets immediately, before a delayed handshake reply.
    response(1);
    consume();
    assert(!counted.consecutive_rate_limits() && counted.busy());
    const auto valid = lab_fixtures::reply();
    chat(id, 76561198000000001ULL, valid.data(),
         static_cast<int>(valid.size()));
    counted.tick({});
    assert(counted.received() == 1 && !counted.busy());
    response(15);
    assert(counted.refresh_server(id, {}, error));
    counted.tick({});
    consume();
    consume();
    assert(!counted.cooldown_remaining_ms());
    consume();
    assert(counted.cooldown_seconds() == 30 &&
           counted.cooldown_remaining_ms() > 29000 &&
           !counted.consecutive_rate_limits());
    assert(counted.received() == 1 && counted.data(id)->has_current_address());
    counted.stop();
  }
  // Rate limiting is account-wide: pause the whole queue, preserve snapshots
  // and counts, and never bypass a pause via stop/new search/manual refresh.
  service.set_rate_limit_threshold(1);
  service.set_attempt_limit(100);
  response(1);
  auto_reply(3);
  service.restart(true);
  service.candidates({id});
  finish();
  const auto cached = *service.data(id);
  service.stop();
  response(15);
  assert(service.refresh_server(id, {}, error));
  service.tick({});
  service.stop();
  step();
  assert(!service.cooldown_remaining_ms() && !service.failed() &&
         service.data(id)->revision == cached.revision);
  assert(service.refresh_server(id, {}, error));
  finish();
  assert(service.cooldown_seconds() == 30 &&
         service.cooldown_remaining_ms() > 29000);
  assert(service.received() == 1 && !service.failed() &&
         service.data(id)->has_current_address() &&
         service.data(id)->revision == cached.revision && service.fetching());
  auto limited_joins = joins();
  service.stop();
  service.restart(true, true);
  service.candidates({id, id + 1});
  for (int i = 0; i < 5; ++i) {
    now_ms += 1000;
    service.tick({});
  }
  assert(joins() == limited_joins && service.cooldown_remaining_ms() > 0 &&
         service.failed() == 0);
  auto deadline = now_ms + service.cooldown_remaining_ms();
  now_ms = deadline - 1;
  service.tick({});
  assert(joins() == limited_joins);
  ++now_ms;
  service.tick({});
  step();
  assert(joins() == limited_joins + 1 && service.cooldown_seconds() == 60 &&
         !service.failed());
  deadline = now_ms + service.cooldown_remaining_ms();
  now_ms = deadline;
  service.tick({});
  step();
  assert(service.cooldown_seconds() == 120 && joins() == limited_joins + 2 &&
         !service.failed());
  deadline = now_ms + service.cooldown_remaining_ms();
  now_ms = deadline;
  service.tick({});
  step();
  assert(service.cooldown_seconds() == 120 && joins() == limited_joins + 3);
  const auto recovery_joins = joins();
  // Stop/resume retains the account cooldown but can recover after its
  // deadline.
  service.stop();
  service.resume({id, id + 1});
  response(1);
  auto_reply(3);
  deadline = now_ms + service.cooldown_remaining_ms();
  now_ms = deadline - 1;
  service.tick({});
  assert(joins() == recovery_joins);
  ++now_ms;
  finish();
  assert(service.received() == 1 && service.data(id)->refresh_error.empty());
  assert(joins() ==
         recovery_joins + 1); // Adaptive spacing before the next target.
  now_ms += 4000;
  finish();
  assert(service.received() == 2 && !service.failed() && !service.fetching());
  service.clear();
  data_response(-1);
  std::cout << "Channel sequential acquisition, cancellation, isolation, "
               "continuous discovery and 4105 cached "
               "replies passed\n";
}
