#include "core/entry_check.h"
#include <cmath>

namespace lobbyscreening {
bool EntryCheck::start(std::uint64_t lobby,const MatchSettings& settings,bool close_after_entry) {
    if(!lobby) return false;
    lobby_=lobby; settings_=settings; phase_=EntryPhase::Lobby; present_=false;
    close_after_entry_=close_after_entry;close_deadline_=0;
    message_="正在确认大厅是否可加入。";
    return true;
}
bool EntryCheck::active() const { return phase_==EntryPhase::Lobby || phase_==EntryPhase::Map || phase_==EntryPhase::Quality; }
void EntryCheck::fail(std::string reason) { phase_=EntryPhase::Failed; message_=std::move(reason); }
void EntryCheck::skip() { phase_=EntryPhase::Skipped; message_="已跳过检查，交由游戏继续连接。"; }
void EntryCheck::stop() {
    if(busy()) {phase_=EntryPhase::Cancelled;message_="入厅检查已停止。";}
    present_=false;close_deadline_=0;
}
void EntryCheck::leave() { phase_=EntryPhase::Leaving; message_="正在离开大厅并结束检查。"; }
void EntryCheck::update(const EntryObservation& o,std::uint64_t now) {
    if(phase_==EntryPhase::Idle || phase_==EntryPhase::Cancelled || phase_==EntryPhase::Complete) return;
    if(!now)now=o.game.sampled_ms;
    // An absent sample before the first lobby reply is ordinary pending entry.
    // After admission (or explicit Leave), confirmed absence ends monitoring.
    const bool disconnected=o.game.target_confirmed && o.game.connection==ConnectionState::Disconnected;
    if(o.lobby_left || disconnected || (o.lobby_absent && (present_ || phase_==EntryPhase::Leaving))) {
        const bool leaving=phase_==EntryPhase::Leaving;
        present_=false; phase_=EntryPhase::Cancelled;
        message_=leaving?"已离开大厅，检查已结束。":"当前不在所选大厅，检查已结束。";
        return;
    }
    if(o.lobby_absent) present_=false;
    else if(o.lobby_entered || (o.game.target_confirmed && o.game.server_responded)) present_=true;
    if(!active()) return;
    if(phase_==EntryPhase::Lobby) {
        if(!present_) { message_="当前不在大厅，等待游戏加入所选大厅。"; return; }
        phase_=EntryPhase::Map; message_="已进入大厅，等待地图加载完成。";
    }
    if(phase_==EntryPhase::Map) {
        if(!o.game.target_confirmed || o.game.connection!=ConnectionState::Playing || !o.game.received_data) return;
        phase_=EntryPhase::Quality;
        if(close_after_entry_)close_deadline_=now+10000;
    }
    if(close_after_entry_ && close_deadline_ && now>=close_deadline_){phase_=EntryPhase::Complete;message_="已进入游戏，入厅检查完成。";return;}
    // Admission and map loading have no timeout. Quality stays informational;
    // optional UI completion is handled by the close deadline above.
    if(!o.game.target_confirmed || o.game.connection!=ConnectionState::Playing || !o.game.received_data || o.game.timing_out) {
        message_="等待当前服务器的网络数据。"; return;
    }
    const bool ping=o.game.ping_ms && std::isfinite(*o.game.ping_ms) && *o.game.ping_ms>=0;
    const bool loss=o.game.loss && std::isfinite(*o.game.loss) && *o.game.loss>=0 && *o.game.loss<=1;
    const bool choke=o.game.choke && std::isfinite(*o.game.choke) && *o.game.choke>=0 && *o.game.choke<=1;
    const bool bad=(ping && *o.game.ping_ms>settings_.max_ping_ms) ||
        (loss && *o.game.loss*100>settings_.max_loss_percent) || (choke && *o.game.choke*100>settings_.max_choke_percent);
    message_=bad?"当前网络指标偏高，可离开大厅或直接进入。":
        !ping || !loss || !choke?"部分网络指标尚未读到，继续显示当前连接信息。":"当前网络质量正常。";
}
}
