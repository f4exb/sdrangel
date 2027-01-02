///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Tom Hensel <code@jitter.eu>                                //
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

// meshcore decoder test. Exercises the soft codeword decoder and payload FEC
// status reporting. Standalone executable that aborts on first inconsistency.
// Run from build dir: ./plugins/channelrx/tests/meshcore_decoder_test

#include <QByteArray>

#include <cstdio>
#include <cstdlib>
#include <vector>

#include "meshcoredemodsettings.h"

#include "meshcoredemoddecoderlora.h"

// decodeCodewordSoft is private; this friend accessor exposes it to the test.
struct MeshcoreDemodDecoderLoRaTestAccess
{
    static unsigned char decodeCodewordSoft(
        const std::vector<float>& codewordLLR,
        unsigned int crApp,
        bool& error,
        bool& bad)
    {
        return MeshcoreDemodDecoderLoRa::decodeCodewordSoft(codewordLLR, crApp, error, bad);
    }
};

namespace
{

#define REQUIRE(cond, msg) do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d): %s\n", msg, __LINE__, #cond); \
            std::abort(); \
        } \
        std::printf("  ok: %s\n", msg); \
    } while (0)

typedef MeshcoreDemodDecoderLoRa Decoder;
typedef MeshcoreDemodDecoderLoRaTestAccess Access;

void testCodewordSoftCr45()
{
    bool error = false;
    bool bad = false;

    // CR 4/5 (crApp=1) valid codeword 00000: LLRs -1 select nibble 0.
    std::vector<float> llrsZero(5, -1.0f);
    unsigned char nibble = Access::decodeCodewordSoft(llrsZero, 1U, error, bad);
    REQUIRE(nibble == 0, "CR4/5 codeword 00000 decodes to nibble 0");
    REQUIRE(!error, "CR4/5 codeword 00000 has no hard-decision mismatch");
    REQUIRE(!bad, "CR4/5 codeword 00000 is structurally valid");

    // CR 4/5 valid codeword 11110 (LUT index 15): LLR signs match its bits
    // (1,1,1,1,0) so the soft decision agrees with the hard decision.
    error = false;
    bad = false;
    std::vector<float> llrsFifteen = {1.0f, 1.0f, 1.0f, 1.0f, -1.0f};
    nibble = Access::decodeCodewordSoft(llrsFifteen, 1U, error, bad);
    REQUIRE(nibble == 15, "CR4/5 codeword 11110 decodes to nibble 15");
    REQUIRE(!error, "CR4/5 codeword 11110 has no hard-decision mismatch");
    REQUIRE(!bad, "CR4/5 codeword 11110 is structurally valid");

    // Soft FEC correction: the last LLR is flipped to the opposite hard-decision
    // sign (+0.5 instead of -1) but with a smaller magnitude, so the valid
    // codeword 11110 still wins and error is set. (A literal -1 matches codeword
    // 11110's parity bit and yields error=false.)
    error = false;
    bad = false;
    std::vector<float> llrsCorrected = {1.0f, 1.0f, 1.0f, 1.0f, 0.5f};
    nibble = Access::decodeCodewordSoft(llrsCorrected, 1U, error, bad);
    REQUIRE(nibble == 15, "CR4/5 soft-corrected codeword 11110 decodes to nibble 15");
    REQUIRE(error, "CR4/5 soft FEC sets error when the hard decision is corrected");
    REQUIRE(!bad, "CR4/5 soft-corrected codeword is structurally valid");
}

void testCodewordSoftBad()
{
    bool error = false;
    bool bad = false;

    std::vector<float> llrs(5, -1.0f);

    bad = false;
    unsigned char nibble = Access::decodeCodewordSoft(llrs, 0U, error, bad);
    REQUIRE(bad, "crApp=0 sets bad");
    REQUIRE(nibble == 0, "crApp=0 returns 0");

    error = false;
    bad = false;
    nibble = Access::decodeCodewordSoft(llrs, 5U, error, bad);
    REQUIRE(bad, "crApp=5 sets bad");
    REQUIRE(nibble == 0, "crApp=5 returns 0");

    error = false;
    bad = false;
    std::vector<float> shortLlrs = {1.0f, 1.0f, 1.0f};
    nibble = Access::decodeCodewordSoft(shortLlrs, 4U, error, bad);
    REQUIRE(bad, "CR4/8 LLR shorter than cwLen sets bad");
    REQUIRE(nibble == 0, "short LLR returns 0");
}

void testDecodeBytesSoftNeutralLLR()
{
    // SF=5, no header, nbParityBits=1, packetLength=0, hasCRC=false.
    // FEC status aggregation needs at least headerSymbols (8) symbols and
    // numSymbols >= headerSymbols; with 5-symbol payload blocks that is two
    // blocks: 10 zero symbols and 10 zero magnitude vectors of 32 entries
    // (N = 1 << SF = 32), giving neutral (zero) LLRs.
    const unsigned int spreadFactor = 5U;
    const unsigned int bandwidth = 125000U;
    const unsigned int payloadNbSymbolBits = 5U;
    const unsigned int headerNbSymbolBits = 5U;

    std::vector<std::vector<float>> magnitudes(
        10U, std::vector<float>(1U << spreadFactor, 0.0f));
    std::vector<unsigned short> symbols(10U, 0U);

    QByteArray bytes;
    bool hasCRC = false;
    unsigned int nbParityBits = 1U;
    unsigned int packetLength = 0U;
    bool earlyEOM = true;
    int headerParityStatus = MeshcoreDemodSettings::ParityUndefined;
    bool headerCRCStatus = false;
    int payloadParityStatus = MeshcoreDemodSettings::ParityUndefined;
    bool payloadCRCStatus = false;

    Decoder::decodeBytesSoft(
        bytes,
        magnitudes,
        symbols,
        spreadFactor,
        bandwidth,
        payloadNbSymbolBits,
        headerNbSymbolBits,
        false,
        hasCRC,
        nbParityBits,
        packetLength,
        earlyEOM,
        headerParityStatus,
        headerCRCStatus,
        payloadParityStatus,
        payloadCRCStatus
    );

    REQUIRE(!earlyEOM, "decodeBytesSoft neutral LLRs finishes without earlyEOM");
    REQUIRE(payloadParityStatus == MeshcoreDemodSettings::ParityOK,
            "neutral LLRs report payload parity OK (not ParityUndefined)");
    REQUIRE(payloadCRCStatus, "no CRC configured reports payload CRC OK");
    REQUIRE(bytes.isEmpty(), "zero-length packet produces empty output");
}

void testDecodeBytesSoftEarlyEomParity()
{
    // Truncated payload: the decoded codewords so far are clean, so the early
    // end-of-message return reports ParityOK rather than leaving ParityUndefined.
    const unsigned int spreadFactor = 5U;
    const unsigned int bandwidth = 125000U;

    std::vector<std::vector<float>> magnitudes(
        10U, std::vector<float>(1U << spreadFactor, 0.0f));
    std::vector<unsigned short> symbols(10U, 0U);

    QByteArray bytes;
    bool hasCRC = false;
    unsigned int nbParityBits = 1U;
    unsigned int packetLength = 100U; // more than the 10 decoded nibbles provide
    bool earlyEOM = false;
    int headerParityStatus = MeshcoreDemodSettings::ParityUndefined;
    bool headerCRCStatus = false;
    int payloadParityStatus = MeshcoreDemodSettings::ParityUndefined;
    bool payloadCRCStatus = false;

    Decoder::decodeBytesSoft(
        bytes,
        magnitudes,
        symbols,
        spreadFactor,
        bandwidth,
        5U,
        5U,
        false,
        hasCRC,
        nbParityBits,
        packetLength,
        earlyEOM,
        headerParityStatus,
        headerCRCStatus,
        payloadParityStatus,
        payloadCRCStatus
    );

    REQUIRE(earlyEOM, "truncated payload reports earlyEOM");
    REQUIRE(payloadParityStatus == MeshcoreDemodSettings::ParityOK,
            "truncated payload reports parity of the decoded codewords");
    REQUIRE(bytes.isEmpty(), "truncated payload produces no output bytes");
}

} // namespace

int main(int argc, char** argv)
{
    (void)argc;
    (void)argv;

    std::printf("meshcore decoder test\n");
    std::printf("[1] testCodewordSoftCr45\n");
    testCodewordSoftCr45();
    std::printf("[2] testCodewordSoftBad\n");
    testCodewordSoftBad();
    std::printf("[3] testDecodeBytesSoftNeutralLLR\n");
    testDecodeBytesSoftNeutralLLR();
    std::printf("[4] testDecodeBytesSoftEarlyEomParity\n");
    testDecodeBytesSoftEarlyEomParity();
    std::printf("\nALL OK\n");
    return 0;
}
