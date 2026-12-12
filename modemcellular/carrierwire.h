///////////////////////////////////////////////////////////////////////////////////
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

#ifndef MODEMCELLULAR_CARRIERWIRE_H_
#define MODEMCELLULAR_CARRIERWIRE_H_

#include <cstdint>
#include <string>
#include <vector>

#include "carrierbatch.h"
#include "carrierradio.h"
#include "speechmeter.h"
#include "export.h"

namespace modemcellular
{

// What the radio plugins and the controller of the cellular base stations send each other, as
// packets of bytes (the plugins are separate libraries; a packet of bytes is a message type they
// all know). Inside one process: native byte order, no versioning.
enum class WireKind : uint8_t
{
    None = 0,
    Batch = 1,          // receiver to controller: received audio; controller to transmitter: audio to send
    Span = 2,           // radio to controller: centre and rate of its stream
    SpanRequest = 3,    // controller to radio: send the span
    Tuning = 4,         // controller to radio: the carriers to run (none: stop)
    TxStatus = 5,       // transmitter to controller: queue fill and underruns per carrier
    Names = 6,          // controller to radio: the names of the networks, for its display
    Speech = 7          // controller to radio: the speech of the calls on its carriers, for its display
};

struct WireSpan
{
    double centre = 0.0;        // Hz
    double sampleRate = 0.0;    // Hz, 0 while the device does not run
};

struct WireTuning
{
    std::vector<CarrierTuning> carriers;
    uint32_t lead = 0;          // transmitter: samples of lead of the queues
    // transmitter: the carriers of its networks not transmitted now (an idle AMPS voice channel),
    // for its display only
    std::vector<CarrierTuning> idle;
};

struct WireTxStatus
{
    std::vector<int> carriers;
    std::vector<uint32_t> fill;
    std::vector<uint64_t> underruns;
};

struct WireNames
{
    static constexpr size_t kMaxName = 255;     // bytes of UTF-8
    // the state of a receiver on a channel nobody sends on now (a voice channel without a call)
    static const char *noCall() { return "no call"; }
    std::vector<int> networks;                  // ids, as the controller numbers the networks
    std::vector<std::string> names;
    std::vector<int> carriers;                  // carrier ids of the networks on air
    std::vector<std::string> types;             // their channel types as the plan names them ("CC/PC", "VC")
    std::vector<std::string> states;            // what each does now ("control", "idle (no call)", "conversation 1234567"); may be empty
};

// The speech of the calls on carriers of the radio, one direction: what the receiver hears from
// the phone (receive radio), what the transmitter sends to it (transmit radio).
struct WireSpeech
{
    struct Carrier
    {
        int carrier = 0;                // id, as in the batches
        bool live = false;              // the call is on; false: the call ended, `call` is the whole call
        SpeechStats recent;             // the last 2 s (live)
        SpeechStats call;               // the whole call
    };
    std::vector<Carrier> carriers;
};

MODEMCELLULAR_API WireKind wireKind(const uint8_t* data, size_t size);

MODEMCELLULAR_API std::vector<uint8_t> encodeBatch(const CarrierBatch& batch);
MODEMCELLULAR_API bool decodeBatch(const uint8_t* data, size_t size, CarrierBatch& batch);

MODEMCELLULAR_API std::vector<uint8_t> encodeSpan(const WireSpan& span);
MODEMCELLULAR_API bool decodeSpan(const uint8_t* data, size_t size, WireSpan& span);

MODEMCELLULAR_API std::vector<uint8_t> encodeSpanRequest();

MODEMCELLULAR_API std::vector<uint8_t> encodeTuning(const WireTuning& tuning);
MODEMCELLULAR_API bool decodeTuning(const uint8_t* data, size_t size, WireTuning& tuning);

MODEMCELLULAR_API std::vector<uint8_t> encodeTxStatus(const WireTxStatus& status);
MODEMCELLULAR_API bool decodeTxStatus(const uint8_t* data, size_t size, WireTxStatus& status);

// None when the lists differ in length or a name is longer than kMaxName
MODEMCELLULAR_API std::vector<uint8_t> encodeNames(const WireNames& names);
MODEMCELLULAR_API bool decodeNames(const uint8_t* data, size_t size, WireNames& names);

MODEMCELLULAR_API std::vector<uint8_t> encodeSpeech(const WireSpeech& speech);
MODEMCELLULAR_API bool decodeSpeech(const uint8_t* data, size_t size, WireSpeech& speech);

} // namespace modemcellular

#endif // MODEMCELLULAR_CARRIERWIRE_H_
