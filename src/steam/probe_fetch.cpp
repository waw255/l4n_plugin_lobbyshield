#include "steam/lobby_probe.h"
#include "steam/probe_route.h"
#include <set>
#include <algorithm>

namespace lobbyscreening {
const ProbeFetchResult* ProbeController::fetch_result(std::uint64_t lobby) const {
    const auto found = fetch_results_.find(lobby);
    return found == fetch_results_.end() ? nullptr : &found->second;
}
std::string ProbeController::server_address(std::uint64_t lobby) const {
    const auto* value = data(lobby);
    if (!value || !value->session.accepted || !value->session.server.available ||
        !value->session.server.ip || !value->session.server.port) return {};
    return ip_text(value->session.server.ip) + ':' + std::to_string(value->session.server.port);
}

bool ProbeController::fetch(const std::vector<std::uint64_t>& lobbies,
                          const ProbeEnvironment& environment, std::string& error) {
    error = probe_join_block(environment);
    if (!error.empty()) return false;
    if (busy() || query_lobby_) { error = "请先离开临时取数大厅，或等待当前请求清理完成。"; return false; }
    std::set<std::uint64_t> unique;
    std::vector<std::uint64_t> queue;
    for (auto id : lobbies) if (id && unique.insert(id).second) queue.push_back(id);
    if (queue.empty()) { error = "没有待获取的大厅。"; return false; }
    if (queue.size() > 4096) { error = "单次最多获取 4096 个大厅，请分批操作。"; return false; }
    if (!ready(queue.front(), error)) return false;
    L4d2JoinProfile profile;
    if (!profile_reader_ || !profile_reader_(profile, error)) {
        if (error.empty()) error = "尚未提供经校验的本机 L4D2 握手身份。";
        return false;
    }
    // Keep completed replies after the small live-observer cache has rotated.
    // Evict only results outside this batch; queued IDs must remain addressable.
    std::size_t added = 0;
    for (auto id : queue) if (!fetch_results_.count(id)) ++added;
    for (auto it = fetch_results_.begin(); it != fetch_results_.end() && fetch_results_.size() + added > 4096;) {
        if (!unique.count(it->first)) it = fetch_results_.erase(it); else ++it;
    }
    for (auto id : queue) {
        auto& result = fetch_results_[id]; result = {}; result.status = "排队中";
        result.snapshot.lobby.id = id;
    }
    fetch_ = {}; fetch_.active = true; fetch_.total = queue.size();
    fetch_queue_ = std::move(queue); fetch_item_finished_ = false;
    fetch_.concurrency = 1; skip_metadata_.store(true);
    status_ = "开始获取服务器加入数据。";
    add_log(status_ + "共 " + std::to_string(fetch_.total) + " 个大厅。");
    tick_fetch(); error.clear(); return true;
}

void ProbeController::finish_fetch_item(ProbeFetchPhase phase, const std::string& message, std::uint64_t received_ms) {
    if (!fetch_.active || !fetch_.current || fetch_item_finished_) return;
    std::string outcome = message; // May refer to the live session being closed.
    if (phase == ProbeFetchPhase::Received) {
        const bool address = record(fetch_.current).session.server.available;
        outcome = std::string(address ? "已取得 ReplyJoinData 和服务器地址。" : "已取得 ReplyJoinData，房主尚未公布服务器地址。") +
            "本次已离厅。";
        record(fetch_.current).session.status = outcome;
    }
    auto& result = fetch_results_.at(fetch_.current);
    const auto ended = received_ms ? received_ms : clock_();
    result.phase = phase; result.status = outcome;
    result.elapsed_ms = ended >= fetch_started_ ? ended - fetch_started_ : 0;
    if (phase == ProbeFetchPhase::Received || phase == ProbeFetchPhase::Rejected) {
        result.reply_ms = ended >= handshake_started_ ? ended - handshake_started_ : 0;
        ++fetch_.received;
        if (phase == ProbeFetchPhase::Rejected) ++fetch_.rejected;
    } else if (phase != ProbeFetchPhase::Cancelled && phase != ProbeFetchPhase::RateLimited) ++fetch_.failed;
    result.snapshot = record(fetch_.current);
    result.snapshot.session.pending = false;
    ++fetch_.finished; fetch_item_finished_ = true;
    add_log("ReplyJoinData 获取：" + outcome + "；总耗时 " + std::to_string(result.elapsed_ms) +
            " ms；入厅 " + std::to_string(result.join_ms) + " ms；回复 " + std::to_string(result.reply_ms) + " ms", 0, fetch_.current);
    leave_current();
    status_ = outcome;
}

void ProbeController::stop_fetch() {
    if (!fetch_.active || fetch_.stopping) return;
    fetch_.stopping = true;
    if (fetch_.current && !fetch_item_finished_) finish_fetch_item(ProbeFetchPhase::Cancelled, "已停止获取。");
    for (std::size_t i = fetch_.finished; i < fetch_queue_.size(); ++i) {
        auto& result = fetch_results_.at(fetch_queue_[i]);
        result.phase = ProbeFetchPhase::Cancelled; result.status = "未发送，已取消。";
    }
    status_ = pending_call_ ? "已停止批量获取，等待迟到入厅结果清理。" : "已停止批量获取。";
    tick_fetch();
}

void ProbeController::try_fetch_handshake() {
    if(!fetch_.active || fetch_item_finished_ || !joined_lobby_ || clock_()<handshake_next_)return;
    std::string error;
    if(send_handshake(joined_lobby_,error))fetch_handshake_error_.clear();
    else {
        fetch_handshake_error_=error;
        fetch_results_.at(fetch_.current).status=error;
        status_="正在等待入厅握手通道就绪："+error;
    }
}
void ProbeController::tick_fetch() {
    if (!fetch_.active) return;
    if (!fetch_item_finished_ && fetch_.current) {
        const auto now = clock_();
        if (pending_call_ && timed_out(fetch_started_, now, 20000)) {
            // Steam cannot cancel JoinLobby. Keep this result registered and
            // do not start a second join until its late outcome is cleaned up.
            finish_fetch_item(ProbeFetchPhase::TimedOut, "入厅超时，等待 Steam 返回后继续下一项。");
        } else if ((joined_lobby_) && timed_out(handshake_started_, now, 5000)) {
            finish_fetch_item(ProbeFetchPhase::TimedOut, fetch_handshake_error_.empty()?
                "5 秒内未收到 ReplyJoinData。":"5 秒内未能完成入厅握手："+fetch_handshake_error_);
        } else { try_fetch_handshake();return; }
    }
    if (pending_call_ || joined_lobby_) return;
    if (fetch_.stopping || fetch_.finished == fetch_.total) {
        fetch_.active = false; fetch_.current = 0; skip_metadata_.store(false);
        fetch_.in_flight = 0;
        status_ = std::string(fetch_.stopping ? "批量已停止" : "批量获取完成") + "：已处理 " +
            std::to_string(fetch_.finished) + '/' + std::to_string(fetch_.total) + "；回复 " +
            std::to_string(fetch_.received) + "（拒绝 " + std::to_string(fetch_.rejected) + "）；未返回 " + std::to_string(fetch_.failed) + "。";
        add_log(status_); return;
    }
    fetch_.current = fetch_queue_[fetch_.finished]; fetch_item_finished_ = false;
    fetch_.in_flight = 1;
    fetch_started_ = fetch_join_started_ = clock_();
    auto& result = fetch_results_.at(fetch_.current);
    std::string error;
        result.phase = ProbeFetchPhase::Joining; result.status = "等待 Steam 入厅。";
        if (!begin_join(fetch_.current, error)) finish_fetch_item(ProbeFetchPhase::Failed, error);
}

}
