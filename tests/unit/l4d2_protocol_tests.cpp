#include "steam/l4d2_protocol.h"
#include "../fixtures/l4d2_packets.h"
#include <algorithm>
#include <cassert>
#include <iostream>

using namespace lobbyscreening;
int main() {
    std::string error; L4d2SessionMessage message;
    const auto reply = lab_fixtures::reply();
    assert(parse_l4d2_message(reply.data(), reply.size(), 2243, message, error));
    assert(message.recipient == 76561198000000000ULL && message.name == "SysSession::ReplyJoinData");
    assert(*message.find("Settings/Server/adronline") == "198.51.100.8:27015");
    assert(*message.find("settings/server/NAME") == "Fixture server" && message.error.empty());
    const auto update = lab_fixtures::update();
    assert(parse_l4d2_message(update.data(), update.size(), 2243, message, error));
    assert(message.name == "SysSession::OnUpdate" && *message.find("Update/server/adronline") == "198.51.100.9:27016");
    const auto rejected = lab_fixtures::rejected();
    assert(parse_l4d2_message(rejected.data(), rejected.size(), 2243, message, error) && message.error == "full");
    std::vector<std::uint8_t> request;
    assert(make_l4d2_join_request({2243,0,"00000000"},76561198000000000ULL,"Fixture Player",request,error));
    assert(request == lab_fixtures::request());
    assert(!make_l4d2_join_request({},76561198000000000ULL,"Fixture Player",request,error));
    assert(!make_l4d2_join_request({2243,0,"00000000"},0,"Fixture Player",request,error));
    assert(!make_l4d2_join_request({2243,0,"00000000"},1,std::string(256,'a'),request,error));
    // Every truncation of an actual response is rejected without partial data.
    for (std::size_t length=0;length<reply.size();++length) {
        assert(!parse_l4d2_message(reply.data(),length,2243,message,error));
        assert(message.fields.empty() && !message.recipient);
    }
    assert(!parse_l4d2_message(reply.data(),reply.size(),2244,message,error));
    auto broken=reply; broken.back()=8;
    assert(!parse_l4d2_message(broken.data(),broken.size(),2243,message,error));
    broken=reply; broken.push_back(0);
    assert(!parse_l4d2_message(broken.data(),broken.size(),2243,message,error));
    broken.assign(4097,0);
    assert(!parse_l4d2_message(broken.data(),broken.size(),2243,message,error));
    // Unsupported types, missing NULs and excessive nesting never escape bounds.
    broken=reply; broken[30]=255;
    assert(!parse_l4d2_message(broken.data(),broken.size(),2243,message,error));
    broken=reply; std::fill(broken.begin()+5,broken.end(),static_cast<std::uint8_t>('a'));
    assert(!parse_l4d2_message(broken.data(),broken.size(),2243,message,error));
    broken.assign(reply.begin(),reply.begin()+30);
    for(int i=0;i<30;++i) { broken.push_back(0); broken.push_back('a'); broken.push_back(0); }
    broken.insert(broken.end(),32,11);
    assert(!parse_l4d2_message(broken.data(),broken.size(),2243,message,error));
    std::cout << "Native L4D2 golden frames, byte order, bounded parsing and malformed inputs passed\n";
}
