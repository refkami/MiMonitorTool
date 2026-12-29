#pragma once
#include <array>
#include <cstdint>
#include <algorithm>

namespace MicWire {
    using Byte = unsigned char;
    using Key = std::array<Byte,16>;
    using Hello = std::array<Byte,44>;
    using Frame = std::array<Byte,960>;
    using Packet = std::array<Byte,988>;
    using Context = std::array<Byte,37>;

    // The transport provides Read/Write and authenticated AES-GCM operations.
    template<class Transport, class Crypto, class Sink>
    void Stream(Transport& tcp, Crypto& crypto, Sink& output) {
        Context aad{};
        tcp.Read(aad.data(), 16);
        Hello hello{};
        crypto.Random(hello.data(), 28);
        std::copy_n(hello.data(), 16, aad.data()+16);
        crypto.Prove(hello.data()+16, aad, hello.data()+28);
        tcp.Write(hello.data(), hello.size());
        aad[32] = 1;
        for (uint32_t seq=0; seq<0x7fffffffU; ++seq) {
            for (int i=0; i<4; ++i) aad[33+i] = static_cast<Byte>(seq >> (24-i*8));
            Packet wire{};
            tcp.Read(wire.data(), wire.size());
            Frame frame{};
            crypto.Open(wire, aad, frame);
            output.Push(frame);
        }
    }
}
