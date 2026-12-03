// A host demo of the 8-byte protocol: no board, no ST-LINK, no key. Each request goes through the real
// CommunicationManager, the real Settings defaults and the AdcStub that simulates the six sensors, over a transport
// that is a buffer. With no argument it plays a fixed session; each argument is one request in hex ("02", "03 F4 01",
// "0390010000000000"); with "-" it reads one request per line from stdin. Missing bytes are zero.
#include "App/Settings.hpp"
#include "Drivers/Transport/CommunicationManager.hpp"
#include "Hal/AdcStub.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <string>

namespace {

using Frame = std::array<uint8_t, 8>;

// A transport that holds the one request in flight and keeps the reply.
struct BufferTransport {
    bool pending = false;
    Frame incoming{};
    Frame reply{};

    bool init() { return true; }

    bool available() const { return pending; }

    bool receive(uint8_t *buffer, size_t length) {
        pending = false;
        for (size_t i = 0; i < length && i < incoming.size(); ++i) {
            buffer[i] = incoming[i];
        }
        return true;
    }

    void transmit(const uint8_t *data, size_t length) {
        for (size_t i = 0; i < length && i < reply.size(); ++i) {
            reply[i] = data[i];
        }
    }
};

// The AdcStub, with its last six readings kept so the demo can print them.
struct ShownAdc {
    Hal::AdcStub stub;
    std::array<uint16_t, Hal::AdcStub::ChannelCount> last{};
    int reads = 0;

    const std::array<uint16_t, Hal::AdcStub::ChannelCount> &readAll() {
        ++reads;
        last = stub.readAll();
        return last;
    }
};

const char *nameOf(uint8_t command) {
    switch (command) {
    case 0x00:
        return "ADC values";
    case 0x01:
        return "transparent threshold";
    case 0x02:
        return "nontransparent threshold";
    case 0x03:
        return "time delay, ms";
    case 0x04:
        return "sensor states";
    case 0x05:
        return "device id";
    default:
        return "unknown command";
    }
}

unsigned wordAt(const Frame &frame, size_t low) {
    return static_cast<unsigned>(frame.at(low)) | (static_cast<unsigned>(frame.at(low + 1)) << 8U);
}

void printFrame(const char *arrow, const Frame &frame) {
    std::printf("%s", arrow);
    for (const uint8_t byte : frame) {
        std::printf(" %02X", static_cast<unsigned>(byte));
    }
}

int hexDigit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

// "02", "03 F4 01", "03:F4:01" or "03F401" -> {02 ...} padded with zeros. False on a stray character or more than
// eight bytes.
bool parse(const std::string &text, Frame &frame) {
    frame = Frame{};
    size_t digits = 0;
    for (const char c : text) {
        if (c == ' ' || c == '\t' || c == ':' || c == ',' || c == '-' || c == '\r') {
            continue;
        }
        const int value = hexDigit(c);
        if (value < 0 || digits >= 2 * frame.size()) {
            return false;
        }
        uint8_t &byte = frame.at(digits / 2);
        byte = static_cast<uint8_t>((byte << 4U) | static_cast<unsigned>(value));
        ++digits;
    }
    // "2" is the byte 02, not 20.
    return digits == 1 || (digits > 0 && digits % 2 == 0);
}

struct Demo {
    Drivers::Transport::CommunicationManager<BufferTransport> manager;
    App::Settings settings;
    ShownAdc adc;

    void exchange(const Frame &request) {
        BufferTransport &transport = manager.getTransport();
        transport.incoming = request;
        transport.reply = Frame{};
        transport.pending = true;
        const int readsBefore = adc.reads;
        manager.process(settings, adc);
        const Frame &reply = transport.reply;

        const bool isWrite = (request[0] & 0x01U) != 0;
        const auto command = static_cast<uint8_t>(request[0] >> 1U);
        printFrame("->", request);
        std::printf("   %s %s\n", isWrite ? "write" : "read ", nameOf(command));
        printFrame("<-", reply);
        std::printf("   ");
        if (command > 0x05) {
            std::printf("echoed, nothing changed\n");
        } else if (command == 0x00 || command == 0x04) {
            if (isWrite) {
                std::printf("echoed, read-only\n");
            } else if (command == 0x00) {
                std::printf("channels 1-3 = %u %u %u\n", wordAt(reply, 1), wordAt(reply, 3), wordAt(reply, 5));
            } else {
                std::printf("full sensors (bit per channel, above %u) = 0x%02X\n",
                            static_cast<unsigned>(settings.nontransparentThreshold), static_cast<unsigned>(reply[1]));
            }
        } else if (isWrite) {
            std::printf("%s set to %u\n", nameOf(command), wordAt(request, 1));
        } else {
            std::printf("%s = %u\n", nameOf(command), wordAt(reply, 1));
        }
        if (adc.reads != readsBefore) {
            std::printf("   AdcStub read #%d, six sensors:", adc.reads);
            for (const uint16_t value : adc.last) {
                std::printf(" %u", static_cast<unsigned>(value));
            }
            std::printf("\n");
        }
    }

    // False if the text is not a frame; the session goes on.
    bool run(const std::string &text) {
        Frame request{};
        if (!parse(text, request)) {
            std::printf("?? \"%s\" is not a frame: up to 8 bytes in hex, e.g. \"02\" or \"03 F4 01\"\n", text.c_str());
            return false;
        }
        exchange(request);
        return true;
    }
};

// Synthetic: the defaults, the stub and a few writes - no data from any board.
const std::array<const char *, 9> session{
    "02",        // read transparent threshold -> 1000
    "04",        // read nontransparent threshold -> 3000
    "06",        // read time delay -> 100
    "0A",        // read device id -> 0x123 = 291
    "00",        // read ADC, channels 1-3
    "08",        // read sensor states: 500 < 3000, none full
    "05 90 01",  // write nontransparent threshold = 400
    "08",        // read sensor states: 500 > 400, all six full
    "7E",        // unknown command 0x3F -> echoed
};

}  // namespace

int main(int argc, char **argv) {
    Demo demo;
    demo.manager.init();
    int bad = 0;

    if (argc == 1) {
        std::printf("protocol_demo: a fixed session against the defaults and the AdcStub (synthetic data)\n");
        for (const char *request : session) {
            bad += demo.run(request) ? 0 : 1;
        }
    } else if (argc == 2 && std::string(argv[1]) == "-") {
        std::string line;
        while (std::getline(std::cin, line)) {
            if (line.find_first_not_of(" \t\r") == std::string::npos || line[0] == '#') {
                continue;
            }
            bad += demo.run(line) ? 0 : 1;
        }
    } else {
        for (int i = 1; i < argc; ++i) {
            bad += demo.run(argv[i]) ? 0 : 1;
        }
    }
    return bad == 0 ? 0 : 1;
}
