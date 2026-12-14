///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2016 Andreas Eversberg <jolly@eversberg.eu>                     //
// Copyright (C) 2026 Vasyl Samoilov                                             //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
//                                                                               //
// This program is distributed in the hope that it will be useful,               //
// but WITHOUT ANY WARRANTY; without even the implied warranty of                //
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the                  //
// GNU General Public License V3 for more details.                               //
//                                                                               //
// You should have received a copy of the GNU General Public License             //
// along with this program. If not, see <http://www.gnu.org/licenses/>.          //
///////////////////////////////////////////////////////////////////////////////////

// The short message codec, against the examples of Annex 24 (pages 28 and 29).

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "nmtsms.h"

using namespace modemnmt;

static int g_failures = 0;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++; \
        } \
    } while (0)

typedef std::vector<uint8_t> Bytes;

static const Bytes kHello = {0xc8, 0x22, 0x93, 0xf9, 0x04};         // 'HELLO' in 7-bit characters (page 28)

static void testAlphabet()
{
    Bytes septets = smsGsmEncode("HELLO");

    CHECK(septets == Bytes({0x48, 0x45, 0x4c, 0x4c, 0x4f}));
    CHECK(smsPackSeptets(septets) == kHello);
    CHECK(smsUnpackSeptets(kHello.data(), kHello.size(), 5) == septets);
    CHECK(smsGsmDecode(septets) == "HELLO");

    // seven characters take seven octets less one
    CHECK(smsPackSeptets(smsGsmEncode("1234567")).size() == 7);
    CHECK(smsPackSeptets(smsGsmEncode("12345678")).size() == 7);
    CHECK(smsPackSeptets(smsGsmEncode("123456789")).size() == 8);

    // '@' is 0, '$' is 2, the national letters and the extension table
    CHECK(smsGsmEncode("@$") == Bytes({0x00, 0x02}));
    CHECK(smsGsmEncode("\xc3\xa4\xc3\xb6\xc3\xbc\xc3\x9f") == Bytes({0x7b, 0x7c, 0x7e, 0x1e}));       // a o u umlaut, sz
    CHECK(smsGsmEncode("[]{}\\^~|") == Bytes({0x1b, 0x3c, 0x1b, 0x3e, 0x1b, 0x28, 0x1b, 0x29, 0x1b, 0x2f, 0x1b, 0x14, 0x1b, 0x3d, 0x1b, 0x40}));
    CHECK(smsGsmEncode("\xe2\x82\xac") == Bytes({0x1b, 0x65}));                                       // euro
    CHECK(smsGsmEncode("\xe4\xb8\xad") == Bytes({0x3f}));                                              // not in the alphabet: '?'
    CHECK(smsGsmEncode("\xff") == Bytes({0x3f}));                                                      // broken UTF-8

    // every character of the table comes back
    Bytes all;

    for (int i = 0; i < 128; i++)
    {
        if (i != 0x1b) {
            all.push_back(static_cast<uint8_t>(i));
        }
    }
    CHECK(smsGsmEncode(smsGsmDecode(all)) == all);
    CHECK(smsGsmDecode(smsGsmEncode("[A\xe2\x82\xac]")) == "[A\xe2\x82\xac]");
    CHECK(smsGsmDecode(Bytes({0x1b, 0x7f})) == "\xc3\xa0");           // not in the extension table: the character itself
    CHECK(smsGsmDecode(Bytes({0x41, 0x1b})) == "A ");                 // a dangling escape is a blank
    CHECK(smsGsmDecode(Bytes({0x1b, 0x1b})) == " ");
    CHECK(smsGsmDecode(Bytes({0x1b, 0x0a})) == "\x0c");              // form feed

    // 160 characters in 140 octets and back
    const Bytes long160(160, 0x5a);

    CHECK(smsPackSeptets(long160).size() == 140);
    CHECK(smsUnpackSeptets(smsPackSeptets(long160).data(), 140, 160) == long160);
}

static void testAddresses()
{
    Bytes out;

    // '+35849654321': 12 semi-octets, international, digits swapped in pairs (page 28)
    CHECK(smsEncodeAddress("+35849654321", out));
    CHECK(out == Bytes({0x0c, 0x91, 0x3d, 0x85, 0x94, 0x56, 0x34, 0x12}));
    // a zero is 1010, an odd number is filled with 1111 (page 29)
    out.clear();
    CHECK(smsEncodeAddress("+358400654321", out));
    CHECK(out == Bytes({0x0d, 0x91, 0x3d, 0x85, 0xa4, 0x6a, 0x45, 0x23, 0xf1}));
    out.clear();
    CHECK(smsEncodeAddress("*#12", out));
    CHECK(out == Bytes({0x04, 0x81, 0xcb, 0x21}));

    std::string number;
    size_t used = 0;

    CHECK(smsDecodeAddress(out.data(), out.size(), number, used) == SmsParse::Ok && number == "*#12" && used == 4);
    const Bytes international = {0x0d, 0x91, 0x3d, 0x85, 0xa4, 0x6a, 0x45, 0x23, 0xf1, 0x99};
    CHECK(smsDecodeAddress(international.data(), international.size(), number, used) == SmsParse::Ok);
    CHECK(number == "+358400654321" && used == 9);
    // an international address without the plus gets it
    const Bytes noPlus = {0x02, 0x91, 0x21};
    CHECK(smsDecodeAddress(noPlus.data(), noPlus.size(), number, used) == SmsParse::Ok && number == "+12");

    // short, and not an address
    CHECK(smsDecodeAddress(international.data(), 1, number, used) == SmsParse::NeedMore);
    CHECK(smsDecodeAddress(international.data(), 5, number, used) == SmsParse::NeedMore);
    const Bytes longer = {0x30, 0x91, 0x21, 0, 0};
    CHECK(smsDecodeAddress(longer.data(), longer.size(), number, used) == SmsParse::NeedMore);   // 48 digits need 24 octets
    // taken as received: any type, a filler or an unused code inside the number is '?', a plus
    // anywhere
    const Bytes noTypeBit = {0x02, 0x11, 0x21};
    CHECK(smsDecodeAddress(noTypeBit.data(), noTypeBit.size(), number, used) == SmsParse::Ok && number == "+12");
    const Bytes filler = {0x02, 0x91, 0xf1};
    CHECK(smsDecodeAddress(filler.data(), filler.size(), number, used) == SmsParse::Ok && number == "+1?");
    const Bytes unused = {0x04, 0x81, 0x21, 0xe3};
    CHECK(smsDecodeAddress(unused.data(), unused.size(), number, used) == SmsParse::Ok && number == "123?");
    const Bytes midPlus = {0x03, 0x81, 0xd1, 0x32};
    CHECK(smsDecodeAddress(midPlus.data(), midPlus.size(), number, used) == SmsParse::Ok && number == "1+2");
    const Bytes odd = {0x03, 0x81, 0x21, 0xf3};
    CHECK(smsDecodeAddress(odd.data(), odd.size(), number, used) == SmsParse::Ok && number == "123" && used == 4);
    const Bytes alpha = {0x04, 0xd0, 0x00, 0x00};
    CHECK(smsDecodeAddress(alpha.data(), alpha.size(), number, used) == SmsParse::Ok && used == 4);
    // up to 20 digits: 12 octets with the length and the type
    out.clear();
    CHECK(smsEncodeAddress(std::string(20, '7'), out) && out[0] == 20 && out.size() == 12);
    out.clear();
    CHECK(smsEncodeAddress(std::string(20, '7') + "--", out) && out[0] == 20);

    // characters that are no digit are left out; a plus sign is a digit wherever it is
    out.clear();
    CHECK(smsEncodeAddress("12a4", out));
    CHECK(out == Bytes({0x03, 0x81, 0x21, 0xf4}));
    out.clear();
    CHECK(smsEncodeAddress("1 2-3", out));
    CHECK(out == Bytes({0x03, 0x81, 0x21, 0xf3}));
    out.clear();
    CHECK(smsEncodeAddress("12+4", out));
    CHECK(out == Bytes({0x04, 0x81, 0x21, 0x4d}));

    // type and numbering plan from the caller
    out.clear();
    CHECK(smsEncodeAddress("12", out, 2, 8));
    CHECK(out == Bytes({0x02, 0xa8, 0x21}));
    out.clear();
    CHECK(smsEncodeAddress("12", out, 0, 9));
    CHECK(out == Bytes({0x02, 0x89, 0x21}));

    // what cannot be coded: nothing, no digit, over 20 digits
    out.clear();
    CHECK(!smsEncodeAddress("", out));
    CHECK(!smsEncodeAddress("abc", out));
    CHECK(!smsEncodeAddress(std::string(21, '1'), out));
    CHECK(out.empty());
}

static void testTime()
{
    SmsTime t;

    t.year = 96;
    t.month = 12;
    t.day = 24;
    t.hour = 13;
    t.minute = 35;
    t.second = 4;
    t.zoneQuarters = 0;
    // 24.12.96 13:35:04 (page 28): the zero of the seconds is 1010
    Bytes bytes = smsEncodeTime(t);

    CHECK(Bytes(bytes.begin(), bytes.begin() + 6) == Bytes({0x69, 0x21, 0x42, 0x31, 0x53, 0x4a}));
    CHECK(bytes[6] == 0xa0);                            // zone 0: the units zero is 1010
    SmsTime back;
    CHECK(smsDecodeTime(bytes.data(), bytes.size(), back) == SmsParse::Ok);
    CHECK(back.year == 96 && back.month == 12 && back.day == 24 && back.hour == 13 && back.minute == 35 && back.second == 4);

    // all values of the digits, with zeros; the zone with its sign in bit 3 of the first semi-octet
    for (int zone : {-47, -8, -1, 0, 1, 4, 8, 23, 48})
    {
        SmsTime u;

        u.year = 7;
        u.month = 10;
        u.day = 30;
        u.hour = 0;
        u.minute = 10;
        u.second = 59;
        u.zoneQuarters = zone;
        const Bytes b = smsEncodeTime(u);
        SmsTime v;
        CHECK(smsDecodeTime(b.data(), b.size(), v) == SmsParse::Ok);

        CHECK(v.year == 7 && v.month == 10 && v.day == 30 && v.hour == 0 && v.minute == 10 && v.second == 59);
        CHECK(v.zoneQuarters == zone);
    }
    t.zoneQuarters = 8;
    CHECK(smsEncodeTime(t)[6] == 0x80);                 // two hours east: units 8 in the high nibble
    t.zoneQuarters = -8;
    CHECK(smsEncodeTime(t)[6] == 0x88);
}

static void testDeliverExample()
{
    SmsDeliver m;
    Bytes out;

    m.originator = "+35849654321";
    m.text = "HELLO";
    m.time.year = 96;
    m.time.month = 12;
    m.time.day = 24;
    m.time.hour = 13;
    m.time.minute = 35;
    m.time.second = 4;
    CHECK(smsBuildDeliver(m, 1, out));

    // RP-MT-DATA, reference 1, user data, the length of the TPDU; then page 28
    const Bytes expected = {
        0x01, 0x01, 0x41, 0x18,
        0x04,                                           // SMS-DELIVER, no more messages
        0x0c, 0x91, 0x3d, 0x85, 0x94, 0x56, 0x34, 0x12, // originator
        0x00, 0x00,                                     // protocol, coding scheme
        0x69, 0x21, 0x42, 0x31, 0x53, 0x4a, 0xa0,       // time, zone 0 (page 28 has 08h)
        0x05, 0xc8, 0x22, 0x93, 0xf9, 0x04              // 5 characters
    };
    CHECK(out == expected);
    CHECK(out[3] == out.size() - 4);

    // an 8-bit text goes with the DCS of its NMT Character Set: 0x30 + set (Annex 24 4.3); a GSM text keeps 0x00
    m.text = "A<0x85>";
    CHECK(smsBuildDeliver(m, 1, out) && out[14] == 0x30);
    m.set = 2;
    CHECK(smsBuildDeliver(m, 1, out) && out[14] == 0x32 && out[out.size() - 2] == 0x41 && out.back() == 0x85);
    m.text = "HELLO";
    CHECK(smsBuildDeliver(m, 1, out) && out[14] == 0x00);
    m.set = 0;

    // more messages waiting: bit 2 is 0
    m.moreWaiting = true;
    CHECK(smsBuildDeliver(m, 1, out) && out[4] == 0x00);

    // the header before it
    CHECK(smsHeader() == Bytes({0x01, 0x18, 0x53, 0x4d, 0x53, 0x48, 0x18, 0x41, 0x42, 0x43, 0x02}));
    const Bytes withAddress = smsHeader("+358400654321");
    CHECK(withAddress == Bytes({0x01, 0x18, 0x53, 0x4d, 0x53, 0x48, 0x18, 0x41, 0x42, 0x43,
                                0x01, 0x41, 0x0d, 0x91, 0x3d, 0x85, 0xa4, 0x6a, 0x45, 0x23, 0xf1, 0x02}));

    // the answers to the phone
    CHECK(smsRpAckToPhone(7) == Bytes({0x03, 0x07}));
    CHECK(smsRpErrorToPhone(7, SmsCauseMemoryFull) == Bytes({0x05, 0x07, 0x42, 0x01, 0x16}));
    CHECK(smsRpNoMessages(9) == Bytes({0x07, 0x09}));

    // text goes out in the GSM alphabet (DCS 0), other characters as '?'; an escape <0xNN> of 80h
    // or above sends the message in the 8-bit set 0 (DCS 0x30), one octet per character
    m.text = "\xc3\xa4 A";                              // a umlaut is in the GSM alphabet
    CHECK(smsBuildDeliver(m, 1, out) && out[4 + 1 + 8 + 1] == 0x00);
    m.text = "A\xc4\x8d";                               // c with caron is not
    CHECK(smsBuildDeliver(m, 1, out) && out[4 + 1 + 8 + 1] == 0x00);
    CHECK(Bytes(out.end() - 3, out.end()) == Bytes({0x02, 0xc1, 0x1f}));    // "A?" in septets
    m.text = "<0x41>B";                                 // an escape below 80h is a GSM character
    CHECK(smsBuildDeliver(m, 1, out) && out[4 + 1 + 8 + 1] == 0x00);
    CHECK(Bytes(out.end() - 3, out.end()) == Bytes({0x02, 0x41, 0x21}));
    m.text = "caf<0xE9>@";
    CHECK(smsBuildDeliver(m, 1, out));
    CHECK(out[4 + 1 + 8 + 1] == 0x30);
    CHECK(Bytes(out.end() - 6, out.end()) == Bytes({0x05, 'c', 'a', 'f', 0xe9, 0x00}));
    CHECK(out[3] == out.size() - 4);
    m.text = "<0x4>x<0xzz><0x41";                      // no escapes: text
    CHECK(smsBuildDeliver(m, 1, out) && out[4 + 1 + 8 + 1] == 0x00 && out[4 + 1 + 8 + 2 + 7] == 17);
    m.text = "";
    for (int i = 0; i < 160; i++) {
        m.text += "<0xc4>";
    }
    CHECK(smsBuildDeliver(m, 1, out) && out.size() == 4 + 1 + 8 + 2 + 7 + 1 + 160);
    m.text += "<0xc4>";
    CHECK(!smsBuildDeliver(m, 1, out));

    // the address type and numbering plan come from the caller
    m.text = "x";
    m.originator = "358";
    m.originatorType = 1;
    m.originatorPlan = 1;
    CHECK(smsBuildDeliver(m, 1, out) && out[4 + 1 + 1] == 0x91);
    m.originatorType = -1;
    m.originatorPlan = -1;
    CHECK(smsBuildDeliver(m, 1, out) && out[4 + 1 + 1] == 0x81);
    m.originator = "+35849654321";

    // what does not fit
    m.text = std::string(161, 'a');
    CHECK(!smsBuildDeliver(m, 1, out));
    m.text = std::string(160, 'a');
    CHECK(smsBuildDeliver(m, 1, out) && out.size() == 4 + 1 + 8 + 2 + 7 + 1 + 140);
    m.text = std::string(80, '[');                       // 160 septets with the escapes
    CHECK(smsBuildDeliver(m, 1, out));
    m.text = std::string(81, '[');
    CHECK(!smsBuildDeliver(m, 1, out));
    m.text = "x";
    m.originator = "not a number";
    CHECK(!smsBuildDeliver(m, 1, out));
}

// Page 29: a message from the phone. The length of the TPDU in the example (19) does not match its
// octets (20); the fields tell where the message ends.
static const Bytes kSubmit = {
    0x00, 0x01,
    0x0c, 0x91, 0x3d, 0x85, 0x94, 0x21, 0x43, 0x65,     // originator +35849123456
    0x41, 0x13,
    0x11, 0x01,
    0x0d, 0x91, 0x3d, 0x85, 0xa4, 0x6a, 0x45, 0x23, 0xf1,      // destination +358400654321
    0x00, 0x00, 0x8f,
    0x05, 0xc8, 0x22, 0x93, 0xf9, 0x04
};

static void testSubmitExample()
{
    SmsFromPhone m;
    size_t used = 0;

    CHECK(smsParseFromPhone(kSubmit.data(), kSubmit.size(), m, used) == SmsParse::Ok);
    CHECK(used == kSubmit.size());
    CHECK(m.kind == SmsRpKind::Submit && m.submit.rpRef == 1 && m.rpRef == 1);
    CHECK(m.submit.originator == "+35849123456");
    CHECK(m.submit.destination == "+358400654321");
    CHECK(m.submit.messageRef == 1);
    CHECK(m.submit.text == "HELLO");
    CHECK(m.submit.dcs == 0 && m.submit.hasValidity && m.submit.validity == 0x8f);
    // the codes as received, for a codepage of the receiver
    CHECK(m.submit.codes == Bytes({0x48, 0x45, 0x4c, 0x4c, 0x4f}));

    // more octets after it are not taken
    Bytes more = kSubmit;
    more.push_back(0x77);
    CHECK(smsParseFromPhone(more.data(), more.size(), m, used) == SmsParse::Ok && used == kSubmit.size());

    // every shorter start needs more
    for (size_t n = 0; n < kSubmit.size(); n++) {
        CHECK(smsParseFromPhone(kSubmit.data(), n, m, used) == SmsParse::NeedMore);
    }

    // without a validity period, with an absolute one, with the other coding schemes
    Bytes noVp = kSubmit;
    noVp[12] = 0x01;                                    // SUBMIT without validity period
    noVp.erase(noVp.begin() + 25);                      // the validity octet
    CHECK(smsParseFromPhone(noVp.data(), noVp.size(), m, used) == SmsParse::Ok);
    CHECK(!m.submit.hasValidity && m.submit.text == "HELLO");

    Bytes absolute = kSubmit;
    absolute[12] = 0x19;                                // VPF 11: seven octets
    absolute.insert(absolute.begin() + 26, 6, 0x00);
    CHECK(smsParseFromPhone(absolute.data(), absolute.size(), m, used) == SmsParse::Ok && m.submit.text == "HELLO");

    Bytes eight = kSubmit;
    eight[24] = 0x30;                                   // a national set: 5 characters in 5 octets
    eight.resize(27);
    for (uint8_t c : {'H', 'E', 'L', 'L', 'O'}) {
        eight.push_back(c);
    }
    CHECK(smsParseFromPhone(eight.data(), eight.size(), m, used) == SmsParse::Ok && m.submit.text == "HELLO");
    eight[27] = 0xe4;                                   // beyond the first 128: an escape
    CHECK(smsParseFromPhone(eight.data(), eight.size(), m, used) == SmsParse::Ok && m.submit.text == "<0xe4>ELLO");
    eight[24] = 0x04;                                   // 8-bit data of another kind
    CHECK(smsParseFromPhone(eight.data(), eight.size(), m, used) == SmsParse::Error);

    // damaged
    Bytes bad = kSubmit;
    bad[10] = 0x42;                                     // not the user data element
    CHECK(smsParseFromPhone(bad.data(), bad.size(), m, used) == SmsParse::Error);
    bad = kSubmit;
    bad[12] = 0x10;                                     // not an SMS-SUBMIT
    CHECK(smsParseFromPhone(bad.data(), bad.size(), m, used) == SmsParse::Error);
    bad = kSubmit;
    bad[12] = 0x09;                                     // reserved validity format: one octet
    CHECK(smsParseFromPhone(bad.data(), bad.size(), m, used) == SmsParse::Ok && m.submit.text == "HELLO");
    bad = kSubmit;
    bad[0] = 0x08;                                      // spare bits are ignored
    CHECK(smsParseFromPhone(bad.data(), bad.size(), m, used) == SmsParse::Ok && m.submit.text == "HELLO");
    bad[0] = 0x01;                                      // a message to the phone, not from it
    CHECK(smsParseFromPhone(bad.data(), bad.size(), m, used) == SmsParse::Error && used == bad.size());
    bad = kSubmit;
    bad[12] = 0x51;                                     // the user data header bit is not looked at
    CHECK(smsParseFromPhone(bad.data(), bad.size(), m, used) == SmsParse::Ok && m.submit.text == "HELLO");
    bad = kSubmit;
    bad[12] = 0x03;                                     // a reserved kind of TPDU
    CHECK(smsParseFromPhone(bad.data(), bad.size(), m, used) == SmsParse::Error);
    bad = kSubmit;
    bad[26] = 0xa1;                                     // 161 characters
    CHECK(smsParseFromPhone(bad.data(), bad.size(), m, used) == SmsParse::Error);
}

static void testOtherMessages()
{
    SmsFromPhone m;
    size_t used = 0;

    // RP-ACK, RP-ERROR (page 29), with and without the cause
    CHECK(smsParseFromPhone(Bytes({0x02, 0x01}).data(), 2, m, used) == SmsParse::Ok);
    CHECK(m.kind == SmsRpKind::Ack && m.rpRef == 1 && used == 2);
    const Bytes error = {0x04, 0x01, 0x42, 0x01, 0x6f};
    CHECK(smsParseFromPhone(error.data(), error.size(), m, used) == SmsParse::Ok);
    CHECK(m.kind == SmsRpKind::Error && m.cause == 0x6f && used == 5);
    CHECK(smsParseFromPhone(error.data(), 4, m, used) == SmsParse::NeedMore);
    CHECK(smsParseFromPhone(error.data(), 2, m, used) == SmsParse::NeedMore);
    const Bytes noCause = {0x04, 0x02, 0x00};
    CHECK(smsParseFromPhone(noCause.data(), noCause.size(), m, used) == SmsParse::Ok && m.cause == 0 && used == 2);

    // memory available and ready to receive (page 31): reference, address
    const Bytes ready = {0x07, 0x03, 0x0c, 0x91, 0x3d, 0x85, 0x94, 0x21, 0x43, 0x65};
    CHECK(smsParseFromPhone(ready.data(), ready.size(), m, used) == SmsParse::Ok);
    CHECK(m.kind == SmsRpKind::ReadyToReceive && m.rpRef == 3 && m.address == "+35849123456" && used == ready.size());
    Bytes memory = ready;
    memory[0] = 0x06;
    CHECK(smsParseFromPhone(memory.data(), memory.size(), m, used) == SmsParse::Ok && m.kind == SmsRpKind::MemoryAvailable);
    CHECK(smsParseFromPhone(ready.data(), 6, m, used) == SmsParse::NeedMore);

    // messages that a phone does not send
    for (uint8_t mti : {1, 3, 5})
    {
        const Bytes b = {mti, 0x01, 0x00, 0x00, 0x00};

        CHECK(smsParseFromPhone(b.data(), b.size(), m, used) == SmsParse::Error);
    }
}

// The data come in pieces: nothing is taken until the message is whole.
static void testPieces()
{
    for (size_t piece = 1; piece <= 7; piece++)
    {
        Bytes stream;
        SmsFromPhone m;
        size_t used = 0;
        bool done = false;

        for (size_t i = 0; i < kSubmit.size() && !done; i += piece)
        {
            stream.insert(stream.end(), kSubmit.begin() + static_cast<long>(i),
                          kSubmit.begin() + static_cast<long>(std::min(kSubmit.size(), i + piece)));
            const SmsParse r = smsParseFromPhone(stream.data(), stream.size(), m, used);

            CHECK(r != SmsParse::Error);
            if (r == SmsParse::Ok)
            {
                CHECK(stream.size() == kSubmit.size() && used == kSubmit.size());
                done = true;
            }
        }
        CHECK(done);
    }

    // random octets never crash and never take more than there is
    uint32_t seed = 99;

    for (int round = 0; round < 3000; round++)
    {
        Bytes noise;

        seed = seed * 1664525u + 1013904223u;
        const size_t n = (seed >> 24) % 40;
        for (size_t i = 0; i < n; i++)
        {
            seed = seed * 1664525u + 1013904223u;
            noise.push_back(static_cast<uint8_t>(seed >> 24));
        }
        // some of them start like a real one
        if (!noise.empty() && (round & 1)) {
            noise[0] = 0x00;
        }
        SmsFromPhone m;
        size_t used = 0;

        if (smsParseFromPhone(noise.data(), noise.size(), m, used) == SmsParse::Ok) {
            CHECK(used <= noise.size());
        }
    }
}

static void testTexts()
{
    // the table of GSM 03.38, entry by entry
    const char* expected[] = {
        "@", "\xc2\xa3", "$", "\xc2\xa5", "\xc3\xa8", "\xc3\xa9", "\xc3\xb9", "\xc3\xac", "\xc3\xb2", "\xc3\x87",
        "\n", "\xc3\x98", "\xc3\xb8", "\r", "\xc3\x85", "\xc3\xa5",
        "\xce\x94", "_", "\xce\xa6", "\xce\x93", "\xce\x9b", "\xce\xa9", "\xce\xa0", "\xce\xa8", "\xce\xa3", "\xce\x98",
        "\xce\x9e", nullptr, "\xc3\x86", "\xc3\xa6", "\xc3\x9f", "\xc3\x89"
    };

    for (int i = 0; i < 32; i++)
    {
        if (expected[i]) {
            CHECK(smsGsmDecode(Bytes({static_cast<uint8_t>(i)})) == expected[i]);
        }
    }
    CHECK(smsGsmDecode(Bytes({0x24})) == "\xc2\xa4");
    CHECK(smsGsmDecode(Bytes({0x40})) == "\xc2\xa1");
    CHECK(smsGsmDecode(Bytes({0x5b, 0x5c, 0x5d, 0x5e, 0x5f})) == "\xc3\x84\xc3\x96\xc3\x91\xc3\x9c\xc2\xa7");
    CHECK(smsGsmDecode(Bytes({0x60, 0x7b, 0x7c, 0x7d, 0x7e, 0x7f})) == "\xc2\xbf\xc3\xa4\xc3\xb6\xc3\xb1\xc3\xbc\xc3\xa0");
    CHECK(smsGsmEncode("\xc2\xa4") == Bytes({0x24}));
    CHECK(smsGsmEncode("@") == Bytes({0x00}));
    CHECK(smsGsmEncode("\x0c") == Bytes({0x1b, 0x0a}));

    // broken UTF-8 becomes question marks, one for each broken byte, and does not eat what follows
    CHECK(smsGsmEncode("\xc3\x28") == Bytes({0x3f, 0x28}));
    CHECK(smsGsmEncode("\xc1\x80") == Bytes({0x3f, 0x3f}));
    CHECK(smsGsmEncode("\xe2" "AB") == Bytes({0x3f, 0x41, 0x42}));
    CHECK(smsGsmEncode("\xc3" "A") == Bytes({0x3f, 0x41}));
    CHECK(smsGsmEncode("\xf0\x9f\x98\x80") == Bytes({0x3f}));
    CHECK(smsGsmEncode("\xed\xa0\x80") == Bytes({0x3f, 0x3f, 0x3f}));
    CHECK(smsGsmEncode("\xe0\x80\xaf") == Bytes({0x3f, 0x3f, 0x3f}));
    CHECK(smsGsmEncode("\xe2\x82") == Bytes({0x3f, 0x3f}));

    // unpacking never reads or makes more than the octets hold
    const Bytes five = {1, 2, 3, 4, 5};
    CHECK(smsUnpackSeptets(five.data(), five.size(), 100).size() == 5 * 8 / 7);
    CHECK(smsUnpackSeptets(nullptr, 0, 3).empty());

    // pack and unpack for every length
    for (size_t n = 0; n <= 160; n++)
    {
        Bytes septets;

        for (size_t i = 0; i < n; i++) {
            septets.push_back(static_cast<uint8_t>((i * 5 + 3) & 0x7f));
        }
        const Bytes packed = smsPackSeptets(septets);

        CHECK(packed.size() == (n * 7 + 7) / 8);
        CHECK(smsUnpackSeptets(packed.data(), packed.size(), n) == septets);
    }
}

static void testTimeRange()
{
    SmsDeliver m;
    Bytes out;

    m.originator = "+1";
    m.text = "x";
    CHECK(smsBuildDeliver(m, 0, out));

    m.time.zoneQuarters = 79;
    CHECK(smsBuildDeliver(m, 0, out));
    m.time.zoneQuarters = 80;
    CHECK(!smsBuildDeliver(m, 0, out));
    m.time.zoneQuarters = -80;
    CHECK(!smsBuildDeliver(m, 0, out));
    m.time = SmsTime();
    m.time.year = -1;
    CHECK(!smsBuildDeliver(m, 0, out));
    m.time.year = 100;
    CHECK(!smsBuildDeliver(m, 0, out));
    m.time = SmsTime();
    m.time.month = 13;
    CHECK(!smsBuildDeliver(m, 0, out));
    m.time = SmsTime();
    m.time.hour = 24;
    CHECK(!smsBuildDeliver(m, 0, out));

    // zeros and a leap second
    SmsTime t;

    t.year = 0;
    t.month = 0;
    t.day = 0;
    t.hour = 0;
    t.minute = 0;
    t.second = 60;
    const Bytes b = smsEncodeTime(t);
    CHECK(b == Bytes({0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xa6, 0xa0}));
    // a time stamp of nibbles that are no digits stays below 100
    const Bytes wild = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    SmsTime w;
    CHECK(smsDecodeTime(wild.data(), wild.size(), w) == SmsParse::Ok);
    CHECK(w.year <= 99 && w.month <= 99 && w.second <= 99 && w.zoneQuarters >= -79 && w.zoneQuarters <= 79);

    // a time stamp is 7 octets: fewer are not read (nothing is read past their end)
    for (size_t length = 0; length < 7; length++)
    {
        SmsTime s;
        s.year = 42;
        CHECK(smsDecodeTime(wild.data(), length, s) == SmsParse::NeedMore);
        CHECK(s.year == 42);
    }
    CHECK(smsDecodeTime(nullptr, 7, w) == SmsParse::NeedMore);
}

static void testErrorsWithMore()
{
    SmsFromPhone m;
    size_t used = 0;

    // the length of the cause element rules, and a user data element behind it is part of the message
    const Bytes two = {0x04, 0x01, 0x42, 0x02, 0x6f, 0x00};
    CHECK(smsParseFromPhone(two.data(), two.size(), m, used) == SmsParse::Ok && m.cause == 0x6f && used == 6);
    const Bytes withReport = {0x04, 0x01, 0x42, 0x01, 0x16, 0x41, 0x02, 0x00, 0xd3};
    CHECK(smsParseFromPhone(withReport.data(), withReport.size(), m, used) == SmsParse::Ok && m.cause == 0x16 && used == 9);
    for (size_t n = 5; n < withReport.size(); n++) {
        CHECK(smsParseFromPhone(withReport.data(), n, m, used) == SmsParse::NeedMore || n == 5);
    }
    const Bytes ackReport = {0x02, 0x01, 0x41, 0x02, 0x00, 0x00};
    CHECK(smsParseFromPhone(ackReport.data(), ackReport.size(), m, used) == SmsParse::Ok && used == 6);
    CHECK(smsParseFromPhone(ackReport.data(), 4, m, used) == SmsParse::NeedMore);

    // an error leaves nothing in the stream
    const Bytes junk = {0x55, 0x01, 0x02};
    CHECK(smsParseFromPhone(junk.data(), junk.size(), m, used) == SmsParse::Ok || used == junk.size());
    const Bytes header = smsHeader();
    CHECK(smsParseFromPhone(header.data(), header.size(), m, used) == SmsParse::Error && used == header.size());

    // two messages in a row
    Bytes both = kSubmit;
    both.insert(both.end(), kSubmit.begin(), kSubmit.end());
    CHECK(smsParseFromPhone(both.data(), both.size(), m, used) == SmsParse::Ok && used == kSubmit.size());
    CHECK(smsParseFromPhone(both.data() + used, both.size() - used, m, used) == SmsParse::Ok && used == kSubmit.size());

    // an 8-bit message: the escape and the extension table work, national letters are question marks
    Bytes eight = kSubmit;
    eight[24] = 0x30;
    eight.resize(27);
    for (uint8_t c : {uint8_t(0x1b), uint8_t(0x3c), uint8_t('A'), uint8_t(0x1b)}) {
        eight.push_back(c);
    }
    eight[26] = 4;
    CHECK(smsParseFromPhone(eight.data(), eight.size(), m, used) == SmsParse::Ok && m.submit.text == "[A ");

    // the header: an address with a 02h in it is left out
    CHECK(smsHeader("12") == smsHeader());
    CHECK(smsHeader("+1") == smsHeader());
    CHECK(smsHeader("123") != smsHeader());
}

int main()
{
    testAlphabet();
    testAddresses();
    testTime();
    testDeliverExample();
    testSubmitExample();
    testOtherMessages();
    testPieces();
    testTexts();
    testTimeRange();
    testErrorsWithMore();

    if (g_failures) {
        std::fprintf(stderr, "%d failures\n", g_failures);
        return 1;
    }
    std::printf("short message tests passed\n");
    return 0;
}
