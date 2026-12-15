#include "receiver/protocol.hpp"
#include "../src/transport_codec.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>
using namespace receiver;
static void check(bool v) { if (!v) throw std::runtime_error("transport assertion failed"); }
int main() {
    Reassembler r;
    r.reset(7);
    uvf::Encoder encoder;
    uint32_t sequence = 0;
    auto inject = [&](int w, int h, uint8_t format, Bytes bytes) {
        FrameHeader f{7,++sequence,100,uint16_t(w),uint16_t(h),format,uint32_t(bytes.size())};
        f.stride=1352;
        f.count=uint16_t((f.bytes+1351)/1352);
        std::shared_ptr<const Frame> result;
        for (int i=f.count-1;i>=0;--i) {
            f.index=uint16_t(i);
            f.offset=i*1352;
            auto hdr=encode_frame(f);
            auto part=bytes.subspan(f.offset,std::min<size_t>(1352,bytes.size()-f.offset));
            std::vector<uint8_t> packet(hdr.begin(),hdr.end());
            packet.insert(packet.end(),part.begin(),part.end());
            result=r.accept(packet,1000);
            if (i) {check(!result);check(!r.accept(packet,1001));}
        }
        return result;
    };
    for (int n : {1,65,320,1024}) {
        std::vector<uint8_t> pixels(n*n*4,255);
        for (int i=0;i<n*n;i++) { pixels[4*i]=17;pixels[4*i+1]=89;pixels[4*i+2]=231; }
        for (auto id : {uvf::rgb565,uvf::jpeg98}) {
            auto data=encoder.encode(pixels,n,n,id);
            auto frame=inject(n,n,uint8_t(id),data);
            check(frame && frame->header.format==1 && frame->header.bytes==unsigned(n*n*3));
            check(frame->header.capture_ns==100 && frame->header.sequence==sequence);
            for (int i=0;i<n*n;i++) {
                const auto* p=frame->pixels.data()+3*i;
                if (id==uvf::rgb565) check(p[0]==224 && p[1]==88 && p[2]==16);
                else check(std::abs(int(p[0])-231)<4 && std::abs(int(p[1])-89)<4 && std::abs(int(p[2])-17)<4);
            }
        }
    }
    std::vector<uint8_t> black(64*64*4);
    auto data=encoder.encode(black,64,64,4);
    check(!inject(63,64,4,data));
    check(!inject(64,64,4,data.first(data.size()-1)));
    check(!inject(64,64,3,data));
    check(!inject(64,64,5,data));
    check(bool(inject(64,64,4,data)));
    auto hdr=encode_frame({7,++sequence,1,1024,1024,4,max_frame_bytes+1,0,0,4096,1024});
    std::vector<uint8_t> bad(1072);
    std::copy(hdr.begin(),hdr.end(),bad.begin());
    check(!parse_frame(bad));
    std::cout<<"Transport codec and reassembly tests passed\n";
}
