#include "core/hosting.h"
#include <algorithm>
#include <cmath>

namespace lobbyscreening {
void HostingQuality::start(const MatchSettings& settings, std::uint64_t now) {
    settings_ = settings; metrics_ = {}; started_ = next_sample_ = now;
    last_sample_ = 0; valid_ = bad_ = 0; verdict_=QualityVerdict::Pending;
}
QualityVerdict HostingQuality::update(const MatchObservation& o, std::uint64_t now) {
    if(verdict_!=QualityVerdict::Pending) return verdict_;
    const auto duration=static_cast<std::uint64_t>(settings_.quality_seconds)*1000;
    const auto end=started_+duration;
    const auto sampled=o.sampled_ms;
    // Never extend the observation window, or count repaints/unknown timestamps
    // as fresh network data. The verdict and its metrics freeze at the deadline.
    if (sampled && now<=end && sampled>=started_ && now >= next_sample_ && sampled>last_sample_ && sampled <= now && now - sampled <= 500 &&
        o.target_confirmed && o.connection == ConnectionState::Playing && o.received_data && !o.timing_out) {
        last_sample_ = sampled; next_sample_ = now + 250;
        const std::array<std::optional<double>,3> values{o.ping_ms,o.loss,o.choke};
        for (std::size_t i=0;i<values.size();++i) {
            if (!values[i] || !std::isfinite(*values[i]) || *values[i]<0 || (i && *values[i]>1)) continue;
            auto& m=metrics_[i]; m.recent.push_back(*values[i]); if(m.recent.size()>5) m.recent.pop_front();
            auto sorted=std::vector<double>(m.recent.begin(),m.recent.end()); std::sort(sorted.begin(),sorted.end());
            const auto n=sorted.size(); const double median=(sorted[(n-1)/2]+sorted[n/2])*.5;
            const double alpha=m.smoothed?1-std::exp2(-static_cast<double>(sampled-m.last)/1000):1;
            m.smoothed=m.smoothed?*m.smoothed+alpha*(median-*m.smoothed):median;
            m.last=sampled; ++m.samples;
        }
    }
    if(now<started_ || now-started_<duration) return QualityVerdict::Pending;
    valid_=bad_=0;
    const auto required=(std::max<std::uint64_t>)(2,(duration+499)/500);
    const double limits[]={static_cast<double>(settings_.max_ping_ms),settings_.max_loss_percent/100.,settings_.max_choke_percent/100.};
    for(std::size_t i=0;i<metrics_.size();++i) {
        const auto& m=metrics_[i];
        if(m.smoothed && m.samples>=required && end>=m.last && end-m.last<=1000) { ++valid_; if(*m.smoothed>limits[i]) ++bad_; }
    }
    verdict_=valid_<2?QualityVerdict::Insufficient:bad_*2>=valid_?QualityVerdict::Failed:QualityVerdict::Passed;
    return verdict_;
}

const char* host_action_name(HostTaskAction a) {
    switch(a) {
    case HostTaskAction::CancelPlugin:return "取消插件";
    case HostTaskAction::CancelSearch:return "取消搜索";
    case HostTaskAction::Skip:return "跳过换服";
    case HostTaskAction::Close:return "关闭插件";
    case HostTaskAction::Switch:return "换服并继续搜索";
    case HostTaskAction::DisconnectAndStop:return "退服并取消搜索";
    case HostTaskAction::StopOnly:return "仅取消搜索";
    case HostTaskAction::ContinuePlaying:return "继续游玩";
    } return "";
}
const char* host_phase_name(HostMatchPhase p) {
    switch(p) {
    case HostMatchPhase::Idle:return "未运行";
    case HostMatchPhase::Preparing:case HostMatchPhase::Starting:return "正在发起开局";
    case HostMatchPhase::NativeSearch:return "原生搜索服务器";
    case HostMatchPhase::Connecting:return "正在连接服务器";
    case HostMatchPhase::Loading:return "正在加载地图";
    case HostMatchPhase::Assessing:return "观察网络质量";
    case HostMatchPhase::Cancelling:return "正在取消当前尝试";
    case HostMatchPhase::Waiting:return "正在恢复大厅";
    case HostMatchPhase::NeedsDecision:return "等待处理";
    case HostMatchPhase::Complete:return "任务完成";
    case HostMatchPhase::Exhausted:return "队列已用尽";
    case HostMatchPhase::Failed:return "任务异常结束";
    } return "";
}
bool HostServerMatch::start(const std::vector<std::uint64_t>& ordered,std::uint64_t now,int connect_seconds,int loading_seconds) {
    if(active() || ordered.empty() || connect_seconds<1 || loading_seconds<1) return false;
    queue_.clear(); std::set<std::uint64_t> unique;
    for(auto key:ordered) if(key && unique.insert(key).second) queue_.push_back(key);
    if(queue_.empty()) return false;
    ++generation_; index_=0; connect_seconds_=connect_seconds; loading_seconds_=loading_seconds;
    native_start_=local_=false; server_type_="group"; quality_settings_.reset(); failed_.clear(); failures_.clear(); reset_target(now); return true;
}
bool HostServerMatch::start_native(std::uint64_t now,int connect_seconds,int loading_seconds,bool local) {
    if(!start({1},now,connect_seconds,loading_seconds)) return false;
    queue_[0]=0; native_start_=true; local_=local; server_type_=local?"local":"dedicated"; return true;
}
void HostServerMatch::reset_target(std::uint64_t now) {
    phase_=HostMatchPhase::Preparing; phase_started_=now; admitted_=entered_game_=false; dynamic_target_=0; decision_=HostDecision::None;
    connection_started_.reset(); loading_started_.reset(); no_data_since_.reset();
    quality_=HostingQuality{};
}
void HostServerMatch::set_quality(const std::optional<MatchSettings>& s) { quality_settings_=s; }
bool HostServerMatch::requesting(std::uint64_t now) {
    if(phase_!=HostMatchPhase::Preparing) return false;
    if((!native_start_ || local_) && !connection_started_) connection_started_=now;
    phase_=HostMatchPhase::Starting; return true;
}
void HostServerMatch::started(std::uint64_t now) {
    if(!active()) return;
    if((!native_start_ || local_) && !connection_started_) connection_started_=now;
    phase_=loading_started_?HostMatchPhase::Loading:connection_started_?HostMatchPhase::Connecting:HostMatchPhase::NativeSearch;
}
void HostServerMatch::retry(std::uint64_t now) {
    if(active() && phase_!=HostMatchPhase::NeedsDecision && phase_!=HostMatchPhase::Cancelling) {
        phase_=HostMatchPhase::Preparing; phase_started_=now; admitted_=entered_game_=false;
    }
}
void HostServerMatch::recovering(std::uint64_t now) {
    if(active() && phase_!=HostMatchPhase::Waiting) {
        phase_=HostMatchPhase::Waiting; phase_started_=now; admitted_=entered_game_=false;
        no_data_since_.reset();
    }
}
bool HostServerMatch::recovery_expired(std::uint64_t now) const {
    return phase_==HostMatchPhase::Waiting && now>=phase_started_ && now-phase_started_>=30000;
}
bool HostServerMatch::bind_target(std::uint64_t key,std::uint64_t now) {
    if(!active() || !native_start_ || local_ || !key) return false;
    if(!dynamic_target_) { dynamic_target_=key; if(!connection_started_) connection_started_=now; }
    return dynamic_target_==key && !blacklisted(key);
}
MatchEvent HostServerMatch::observe(const MatchObservation& o,std::uint64_t now) {
    if(!active() || phase_==HostMatchPhase::Cancelling || phase_==HostMatchPhase::Waiting) return MatchEvent::None;
    if(phase_==HostMatchPhase::NeedsDecision && decision_==HostDecision::Ownership) return MatchEvent::None;
    // A late loaded-map sample cannot turn an already expired attempt into a
    // success. Unknown ownership still requires a decision before any effect.
    if(expired(now)) {
        if(o.target_confirmed) return MatchEvent::NeedsDisconnect;
        needs_decision(); return MatchEvent::NeedsDecision;
    }
    if(o.target_confirmed && (o.connection==ConnectionState::Disconnected || o.timing_out)) return MatchEvent::NeedsDisconnect;
    if(o.target_confirmed && !o.lobby_waiting && o.server_responded &&
       (o.connection==ConnectionState::Connecting || o.connection==ConnectionState::Loading || o.connection==ConnectionState::Playing) &&
       (!local_ || o.connection==ConnectionState::Loading || o.connection==ConnectionState::Playing)) admitted_=true;
    // A manual quality decision must not hide a later, confirmed connection
    // failure. Unknown ownership still prevents automatic disconnection.
    if(phase_==HostMatchPhase::NeedsDecision) {
        if(entered_game_ && o.target_confirmed) {
            if(o.received_data && o.connection==ConnectionState::Playing) no_data_since_.reset();
            else {
                if(!no_data_since_) no_data_since_=now;
                if(now>=*no_data_since_ && now-*no_data_since_>=3000) return MatchEvent::NeedsDisconnect;
            }
        }
        return MatchEvent::None;
    }
    if(o.target_confirmed && !o.lobby_waiting && o.connection!=ConnectionState::Unknown && !connection_started_) connection_started_=now;
    if(o.target_confirmed && (o.connection==ConnectionState::Loading || o.connection==ConnectionState::Playing) && !loading_started_) {
        loading_started_=now; phase_=HostMatchPhase::Loading;
    }
    if(o.target_confirmed && o.connection==ConnectionState::Playing) entered_game_=true;
    if(o.target_confirmed && o.connection==ConnectionState::Playing && !o.received_data) {
        if(!no_data_since_) no_data_since_=now;
        if(now>=*no_data_since_ && now-*no_data_since_>=3000) return MatchEvent::NeedsDisconnect;
    } else if(o.target_confirmed && o.received_data) no_data_since_.reset();
    if(o.target_confirmed && o.connection==ConnectionState::Playing && o.received_data && phase_!=HostMatchPhase::Assessing) {
        entered_game_=true;
        if(local_ || !quality_settings_) { accept(); return MatchEvent::Accepted; }
        quality_.start(*quality_settings_,now); phase_=HostMatchPhase::Assessing; phase_started_=now;
    }
    if(phase_==HostMatchPhase::Assessing) {
        if(!o.target_confirmed || o.connection==ConnectionState::Unknown) { needs_decision(); return MatchEvent::NeedsDecision; }
        if(!o.received_data || o.connection!=ConnectionState::Playing) {
            if(!no_data_since_) no_data_since_=now;
            if(now>=*no_data_since_ && now-*no_data_since_>=3000) return MatchEvent::NeedsDisconnect;
        } else no_data_since_.reset();
        const auto verdict=quality_.update(o,now);
        if(verdict==QualityVerdict::Passed && o.received_data) { accept(); return MatchEvent::Accepted; }
        if(verdict==QualityVerdict::Failed) return MatchEvent::NeedsDisconnect;
        if(verdict==QualityVerdict::Insufficient) { needs_decision(HostDecision::Quality); return MatchEvent::NeedsDecision; }
    } else if(phase_!=HostMatchPhase::Preparing && phase_!=HostMatchPhase::Starting)
        phase_=loading_started_?HostMatchPhase::Loading:connection_started_?HostMatchPhase::Connecting:HostMatchPhase::NativeSearch;
    return MatchEvent::None;
}
void HostServerMatch::observe(bool target,bool loading,bool playing,bool received,std::uint64_t now) {
    MatchObservation o; o.target_confirmed=target; o.received_data=received;
    o.server_responded=target && (loading || playing || received);
    o.connection=playing?ConnectionState::Playing:loading?ConnectionState::Loading:ConnectionState::Connecting; observe(o,now);
}
void HostServerMatch::blacklist_target(const std::string& reason) {
    const auto key=target(); if(key) failed_.insert(key);
    failures_.push_back((key?ip_text(static_cast<std::uint32_t>(key>>16))+":"+std::to_string(static_cast<std::uint16_t>(key)):"原生开局")+"："+reason);
    if(failures_.size()>128) failures_.erase(failures_.begin());
}
void HostServerMatch::finish(HostMatchPhase phase) { phase_=phase; ++generation_; failed_.clear(); }
void HostServerMatch::accept() { finish(HostMatchPhase::Complete); }
void HostServerMatch::stop() { finish(HostMatchPhase::Idle); }
void HostServerMatch::fail(const std::string& reason) { failures_.push_back(reason); finish(HostMatchPhase::Failed); }
void HostServerMatch::cancel_attempt(std::uint64_t now) {
    if(phase_!=HostMatchPhase::Cancelling) ++generation_;
    phase_=HostMatchPhase::Cancelling; phase_started_=now;
}
void HostServerMatch::cancelled(std::uint64_t now,bool more) {
    if(!more) stop(); else { phase_=HostMatchPhase::Waiting; phase_started_=now; admitted_=entered_game_=false; }
}
bool HostServerMatch::advance(std::uint64_t now) {
    if(!active()) return false;
    if(native_start_) {
        if(local_) { fail("本地开局超时，任务已结束。"); return false; }
        ++generation_; reset_target(now); return true;
    }
    do { ++index_; } while(index_<queue_.size() && blacklisted(queue_[index_]));
    if(index_>=queue_.size()) { finish(HostMatchPhase::Exhausted); return false; }
    ++generation_; reset_target(now); return true;
}
void HostServerMatch::needs_decision(HostDecision reason) {
    if(active()) {
        if(reason==HostDecision::Ownership && (phase_!=HostMatchPhase::NeedsDecision || decision_!=reason)) ++generation_;
        phase_=HostMatchPhase::NeedsDecision; decision_=reason;
    }
}
bool HostServerMatch::active() const { return phase_!=HostMatchPhase::Idle && phase_!=HostMatchPhase::Complete && phase_!=HostMatchPhase::Exhausted && phase_!=HostMatchPhase::Failed; }
std::uint64_t HostServerMatch::target() const { return native_start_?dynamic_target_:index_<queue_.size()?queue_[index_]:0; }
bool HostServerMatch::timed_phase() const { return phase_==HostMatchPhase::Assessing || connection_started_.has_value() || loading_started_.has_value(); }
std::uint64_t HostServerMatch::duration_ms() const {
    return static_cast<std::uint64_t>(phase_==HostMatchPhase::Assessing && quality_settings_?quality_settings_->quality_seconds:loading_started_?loading_seconds_:connect_seconds_)*1000;
}
std::uint64_t HostServerMatch::remaining_ms(std::uint64_t now) const {
    if(!timed_phase()) return 0;
    const auto start=phase_==HostMatchPhase::Assessing?phase_started_:loading_started_?*loading_started_:*connection_started_;
    const auto duration=duration_ms(); return now<start?duration:now-start>=duration?0:duration-(now-start);
}
bool HostServerMatch::expired(std::uint64_t now) const {
    return active() && phase_!=HostMatchPhase::NeedsDecision && phase_!=HostMatchPhase::Assessing &&
        phase_!=HostMatchPhase::Cancelling && phase_!=HostMatchPhase::Waiting && timed_phase() && !remaining_ms(now);
}
std::vector<HostTaskAction> HostServerMatch::actions() const {
    if(!active()) return {};
    if(phase_==HostMatchPhase::NeedsDecision && decision_==HostDecision::Ownership)
        return admitted_?std::vector<HostTaskAction>{HostTaskAction::Close,HostTaskAction::StopOnly}:
            local_?std::vector<HostTaskAction>{HostTaskAction::CancelPlugin}:std::vector<HostTaskAction>{HostTaskAction::StopOnly};
    if(!admitted_) return local_?std::vector<HostTaskAction>{HostTaskAction::CancelPlugin}:
        native_start_?std::vector<HostTaskAction>{HostTaskAction::CancelSearch}:
        std::vector<HostTaskAction>{HostTaskAction::CancelSearch,HostTaskAction::Skip};
    if(local_) return {HostTaskAction::Close,HostTaskAction::CancelPlugin};
    std::vector<HostTaskAction> result{HostTaskAction::Close};
    if(server_type_!="official" || decision_==HostDecision::Quality) result.push_back(HostTaskAction::Switch);
    result.push_back(HostTaskAction::DisconnectAndStop); result.push_back(HostTaskAction::StopOnly);
    if(phase_==HostMatchPhase::NeedsDecision) result.push_back(HostTaskAction::ContinuePlaying);
    return result;
}
}
