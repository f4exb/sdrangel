///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Tom Hensel <code@jitter.eu>                                //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
//                                                                               //
// modemmeshcore smoke test. Exercises the crypto + ADVERT builder round-trip.   //
// No QtTest infra yet — this is a standalone executable that aborts on first    //
// inconsistency. Run from build dir: ./modemmeshcore/modemmeshcore_smoke        //
///////////////////////////////////////////////////////////////////////////////////

#include "meshcorepacket.h"
#include "meshcore_crypto.h"
#include "meshcore_builders.h"
#include "meshcore_command.h"
#include "meshcore_decoder.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QMap>

#include <cstdio>
#include <cstdlib>

namespace
{

#define REQUIRE(cond, msg) do { \
        if (!(cond)) { \
            std::fprintf(stderr, "FAIL: %s (line %d): %s\n", msg, __LINE__, #cond); \
            std::abort(); \
        } \
        std::printf("  ok: %s\n", msg); \
    } while (0)

QByteArray fromHex(const char* hex) { return QByteArray::fromHex(QByteArray(hex)); }

void testCryptoRoundtrip()
{
    using namespace modemmeshcore;

    // Deterministic 32-byte seed (test vector).
    const QByteArray seed = fromHex("0102030405060708090a0b0c0d0e0f10111213141516171819"
                                    "1a1b1c1d1e1f20");
    REQUIRE(seed.size() == kPubKeySize, "seed is 32 bytes");

    const QByteArray pub32 = detail::derivePubKey(seed);
    REQUIRE(pub32.size() == kPubKeySize, "pub32 derived from seed is 32 bytes");

    // expandedKey(seed) is MeshCore's 64-byte form (clamp(SHA512(seed)[0..32]) || ..).
    const QByteArray expanded = detail::expandedKey(seed);
    REQUIRE(expanded.size() == kPrvKeySize, "expandedKey is 64 bytes");

    // ECDH to self: computing shared secret with our own pub key should succeed
    // and produce 32 bytes. (Round-trip validation: same secret on both sides.)
    const QByteArray sharedSelf = detail::sharedSecret(seed, pub32);
    REQUIRE(sharedSelf.size() == kPubKeySize, "ECDH self-shared secret is 32B");

    // Encrypt-then-MAC round-trip with the self-shared secret.
    const QByteArray plaintext = QByteArray("Hello MeshCore!");
    const QByteArray encrypted = detail::encryptThenMac(sharedSelf, plaintext);
    REQUIRE(!encrypted.isEmpty(), "encryptThenMac produced output");
    REQUIRE(encrypted.size() >= kCipherMacSize + kCipherBlockSize,
            "encryptThenMac output >= 18 bytes");

    const QByteArray decrypted = detail::macThenDecrypt(sharedSelf, encrypted);
    REQUIRE(!decrypted.isEmpty(), "macThenDecrypt validated MAC");
    // decrypted is zero-padded; the prefix must equal the plaintext
    REQUIRE(decrypted.startsWith(plaintext), "decrypted starts with plaintext");

    // MAC tamper: flip one byte in the ciphertext, decrypt should fail
    QByteArray tampered = encrypted;
    tampered[5] = static_cast<char>(static_cast<uint8_t>(tampered[5]) ^ 0x01);
    const QByteArray badDecrypt = detail::macThenDecrypt(sharedSelf, tampered);
    REQUIRE(badDecrypt.isEmpty(), "tampered MAC rejected");

    // Ed25519 sign / verify
    const QByteArray msg = QByteArray("MeshCore signing test message");
    const QByteArray sig = detail::signEd25519(seed, msg);
    REQUIRE(sig.size() == kSignatureSize, "signature is 64 bytes");
    REQUIRE(detail::verifyEd25519(sig, pub32, msg), "signature verifies under pub32");

    // Tampered message must fail verification
    QByteArray badMsg = msg;
    badMsg[0] = static_cast<char>(static_cast<uint8_t>(badMsg[0]) ^ 0x01);
    REQUIRE(!detail::verifyEd25519(sig, pub32, badMsg), "tampered msg fails verify");
}

void testAdvertBuilder()
{
    using namespace modemmeshcore;

    const QByteArray seed = fromHex("0102030405060708090a0b0c0d0e0f10111213141516171819"
                                    "1a1b1c1d1e1f20");
    const QByteArray pub32 = detail::derivePubKey(seed);

    builders::AdvertOptions opts;
    opts.nodeType = AdvertNodeChat;
    opts.name = QStringLiteral("SDRangelTest");
    opts.timestamp = 1700000000U;
    opts.routeType = RouteFlood;

    const QByteArray packet = builders::buildAdvert(seed, pub32, opts);
    REQUIRE(!packet.isEmpty(), "ADVERT packet built");

    // Minimum size: header(1) + path_len(1) + body(pub32+ts4+sig64+flags1+name)
    const int expectedMin = 1 + 1 + kPubKeySize + 4 + kSignatureSize + 1
                            + opts.name.toUtf8().size();
    REQUIRE(packet.size() == expectedMin, "ADVERT exact size matches spec");

    // Header byte: route=Flood(1), payload=Advert(4), version=0
    const uint8_t header = static_cast<uint8_t>(packet[0]);
    REQUIRE((header & kRouteMask) == RouteFlood, "header route = Flood");
    REQUIRE(((header >> kPayloadTypeShift) & kPayloadTypeMask) == PayloadAdvert,
            "header payload = Advert");

    // path_len byte: empty path -> 0
    REQUIRE(static_cast<uint8_t>(packet[1]) == 0, "path_len = 0 (no path)");

    // pubkey at offset 2 must equal pub32
    REQUIRE(packet.mid(2, kPubKeySize) == pub32, "pubkey at offset 2 matches");
}

void testPathLenEncoding()
{
    using namespace modemmeshcore;

    // 1-byte hash mode, 0 hashes -> 0x00
    REQUIRE(encodePathLen(0, 1) == 0x00, "encode(0,1) == 0x00");
    // 1-byte hash mode, 5 hashes -> 0x05
    REQUIRE(encodePathLen(5, 1) == 0x05, "encode(5,1) == 0x05");
    // 2-byte hash mode, 3 hashes -> 0x40 | 3 = 0x43
    REQUIRE(encodePathLen(3, 2) == 0x43, "encode(3,2) == 0x43");
    // 3-byte hash mode, 1 hash  -> 0x80 | 1 = 0x81
    REQUIRE(encodePathLen(1, 3) == 0x81, "encode(1,3) == 0x81");

    // Round-trip
    const PathLen p1 = decodePathLen(0x05);
    REQUIRE(p1.hashCount == 5 && p1.hashSize == 1 && p1.totalBytes == 5,
            "decode(0x05) = {5,1,5}");
    const PathLen p2 = decodePathLen(0x43);
    REQUIRE(p2.hashCount == 3 && p2.hashSize == 2 && p2.totalBytes == 6,
            "decode(0x43) = {3,2,6}");
    const PathLen p3 = decodePathLen(0x81);
    REQUIRE(p3.hashCount == 1 && p3.hashSize == 3 && p3.totalBytes == 3,
            "decode(0x81) = {1,3,3}");
}

} // namespace

void testEncryptedBuilders()
{
    using namespace modemmeshcore;
    namespace b = modemmeshcore::builders;

    const QByteArray seedA = fromHex("0102030405060708090a0b0c0d0e0f10111213141516171819"
                                     "1a1b1c1d1e1f20");
    const QByteArray seedB = fromHex("a1a2a3a4a5a6a7a8a9aaabacadaeafb0"
                                     "b1b2b3b4b5b6b7b8b9babbbcbdbebfc0");
    const QByteArray pubA = detail::derivePubKey(seedA);
    const QByteArray pubB = detail::derivePubKey(seedB);
    REQUIRE(pubA.size() == kPubKeySize, "pubA derived");
    REQUIRE(pubB.size() == kPubKeySize, "pubB derived");

    // ECDH symmetry: shared(A->B) == shared(B->A)
    const QByteArray sharedAB = detail::sharedSecret(seedA, pubB);
    const QByteArray sharedBA = detail::sharedSecret(seedB, pubA);
    REQUIRE(!sharedAB.isEmpty() && sharedAB == sharedBA, "ECDH symmetric");

    // ---- TXT_MSG: A -> B ----
    {
        b::TxtMsgOptions opts;
        opts.timestamp = 1700000001U;
        opts.routeType = RouteDirect;
        const QByteArray text = QByteArray("Hello from A");
        const QByteArray pkt = b::buildTxtMsg(seedA, pubB, text, opts);
        REQUIRE(!pkt.isEmpty(), "TXT_MSG built");

        // Header byte: route=Direct, payload=Txt
        REQUIRE((static_cast<uint8_t>(pkt[0]) & kRouteMask) == RouteDirect,
                "TXT_MSG route=Direct");
        REQUIRE(((static_cast<uint8_t>(pkt[0]) >> kPayloadTypeShift) & kPayloadTypeMask)
                    == PayloadTxt, "TXT_MSG payload=Txt");
        REQUIRE(static_cast<uint8_t>(pkt[1]) == 0, "TXT_MSG path_len=0");

        // dest_hash and src_hash at offsets 2 and 3
        REQUIRE(static_cast<uint8_t>(pkt[2]) == static_cast<uint8_t>(pubB[0]),
                "TXT_MSG dest_hash = pubB[0]");
        REQUIRE(static_cast<uint8_t>(pkt[3]) == static_cast<uint8_t>(pubA[0]),
                "TXT_MSG src_hash  = pubA[0]");

        // RX-side: B decrypts using shared secret.
        const QByteArray macThenCt = pkt.mid(4);
        const QByteArray plaintext = detail::macThenDecrypt(sharedBA, macThenCt);
        REQUIRE(!plaintext.isEmpty(), "TXT_MSG decrypts under B's secret");
        // plaintext layout: ts(4) || flags(1) || text || pad
        REQUIRE(plaintext.size() >= 5 + text.size(), "TXT_MSG plaintext length OK");
        REQUIRE(plaintext.mid(5, text.size()) == text,
                "TXT_MSG plaintext text matches");
    }

    // ---- ANON_REQ: A -> B ----
    {
        b::AnonReqOptions opts;
        opts.timestamp = 1700000002U;
        const QByteArray data = QByteArray("anon-req payload");
        const QByteArray pkt = b::buildAnonReq(seedA, pubB, data, opts);
        REQUIRE(!pkt.isEmpty(), "ANON_REQ built");

        REQUIRE(((static_cast<uint8_t>(pkt[0]) >> kPayloadTypeShift) & kPayloadTypeMask)
                    == PayloadAnonReq, "ANON_REQ payload=AnonReq");

        // dest_hash at 2, sender_pub at 3..3+32
        REQUIRE(static_cast<uint8_t>(pkt[2]) == static_cast<uint8_t>(pubB[0]),
                "ANON_REQ dest_hash = pubB[0]");
        REQUIRE(pkt.mid(3, kPubKeySize) == pubA, "ANON_REQ sender_pub at offset 3");

        // RX-side decrypt
        const QByteArray macThenCt = pkt.mid(3 + kPubKeySize);
        const QByteArray plaintext = detail::macThenDecrypt(sharedBA, macThenCt);
        REQUIRE(!plaintext.isEmpty(), "ANON_REQ decrypts");
        REQUIRE(plaintext.mid(4, data.size()) == data, "ANON_REQ data matches");
    }

    // ---- GRP_TXT: public channel ----
    {
        const QByteArray psk = b::publicChannelPsk();
        REQUIRE(psk.size() == 16, "public PSK is 16 bytes");
        const b::GroupChannel pub = b::GroupChannel::fromPsk("public", psk);
        REQUIRE(pub.isValid(), "public channel valid");
        REQUIRE(pub.hash.size() == 1, "channel hash is 1 byte");
        REQUIRE(pub.secret.size() == kPubKeySize, "channel secret zero-padded to 32");

        b::GrpTxtOptions opts;
        opts.timestamp = 1700000003U;
        const QByteArray text = QByteArray("Test: public message");
        const QByteArray pkt = b::buildGrpTxt(pub, text, opts);
        REQUIRE(!pkt.isEmpty(), "GRP_TXT built");

        REQUIRE(((static_cast<uint8_t>(pkt[0]) >> kPayloadTypeShift) & kPayloadTypeMask)
                    == PayloadGrpTxt, "GRP_TXT payload=GrpTxt");
        REQUIRE(static_cast<uint8_t>(pkt[2]) == static_cast<uint8_t>(pub.hash[0]),
                "GRP_TXT channel_hash matches");

        // Decrypt with channel secret
        const QByteArray macThenCt = pkt.mid(3);
        const QByteArray plaintext = detail::macThenDecrypt(pub.secret, macThenCt);
        REQUIRE(!plaintext.isEmpty(), "GRP_TXT decrypts under channel secret");
        REQUIRE(plaintext.mid(5, text.size()) == text, "GRP_TXT text matches");
    }

    // ---- ACK (firmware payload = ack hash directly, 4 or 6 bytes) ----
    {
        const QByteArray msgHash = fromHex("deadbeef");
        b::AckOptions opts;
        const QByteArray pkt = b::buildAck(msgHash, opts);
        REQUIRE(!pkt.isEmpty(), "ACK built");
        REQUIRE(((static_cast<uint8_t>(pkt[0]) >> kPayloadTypeShift) & kPayloadTypeMask)
                    == PayloadAck, "ACK payload=Ack");
        REQUIRE(pkt.size() == 1 + 1 + 4, "ACK size = header + path_len + ack hash(4)");
        REQUIRE(pkt.mid(2, 4) == msgHash, "ACK ack hash at payload start");

        const QByteArray extHash = fromHex("deadbeef0102");
        const QByteArray pktExt = b::buildAck(extHash, opts);
        REQUIRE(pktExt.size() == 1 + 1 + 6, "ACK extended hash (6 bytes) built");
        REQUIRE(pktExt.mid(2, 6) == extHash, "ACK extended hash payload matches");
    }
}

void testCommandParser()
{
    using namespace modemmeshcore;

    // ---- isCommand ----
    REQUIRE(Packet::isCommand("MESHCORE: type=advert"), "isCommand uppercase prefix");
    REQUIRE(Packet::isCommand("meshcore:type=ack"), "isCommand lowercase no space");
    REQUIRE(!Packet::isCommand("Hello world"), "isCommand rejects plain text");

    // ---- tokenize ----
    {
        QMap<QString, QString> kv;
        QString err;
        REQUIRE(command::tokenize("a=1; b=hello world; c=0xff", kv, err),
                "tokenize ok");
        REQUIRE(kv.value("a") == "1", "tokenize a=1");
        REQUIRE(kv.value("b") == "hello world", "tokenize whitespace value");
        REQUIRE(kv.value("c") == "0xff", "tokenize hex value");
        REQUIRE(kv.size() == 3, "tokenize 3 entries");
    }
    {
        QMap<QString, QString> kv;
        QString err;
        REQUIRE(!command::tokenize("a=1; bad-token", kv, err),
                "tokenize rejects malformed");
        REQUIRE(!err.isEmpty(), "tokenize sets error");
    }

    // ---- ADVERT via command ----
    const QByteArray seedHex = "0102030405060708090a0b0c0d0e0f10"
                               "111213141516171819""1a1b1c1d1e1f20";
    {
        QString cmd = QStringLiteral("MESHCORE: type=advert; seed=") +
                      QString::fromLatin1(seedHex) +
                      QStringLiteral("; name=NodeA; ts=1700000100");
        QByteArray frame;
        QString summary, err;
        REQUIRE(Packet::buildFrameFromCommand(cmd, frame, summary, err),
                "advert command builds");
        REQUIRE(!frame.isEmpty(), "advert frame non-empty");
        // Header: route=Flood, payload=Advert
        REQUIRE((static_cast<uint8_t>(frame[0]) & kRouteMask) == RouteFlood,
                "advert command default route=Flood");
        REQUIRE(((static_cast<uint8_t>(frame[0]) >> kPayloadTypeShift) & kPayloadTypeMask)
                    == PayloadAdvert,
                "advert command payload=Advert");
        REQUIRE(summary.contains("advert"), "advert summary mentions type");
    }

    // ---- TXT_MSG via command ----
    {
        // Generate a destination identity
        const QByteArray destSeed = QByteArray::fromHex(
            "a1a2a3a4a5a6a7a8a9aaabacadaeafb0"
            "b1b2b3b4b5b6b7b8b9babbbcbdbebfc0");
        const QByteArray destPub = detail::derivePubKey(destSeed);

        QString cmd = QStringLiteral("MESHCORE: type=txt_msg; seed=") +
                      QString::fromLatin1(seedHex) +
                      QStringLiteral("; dest=") +
                      QString::fromLatin1(destPub.toHex()) +
                      QStringLiteral("; text=Hello via parser; ts=1700000200");
        QByteArray frame;
        QString summary, err;
        REQUIRE(Packet::buildFrameFromCommand(cmd, frame, summary, err),
                "txt_msg command builds");
        REQUIRE(((static_cast<uint8_t>(frame[0]) >> kPayloadTypeShift) & kPayloadTypeMask)
                    == PayloadTxt, "txt_msg payload=Txt");
    }

    // ---- GRP_TXT via channel=public ----
    {
        QString cmd = QStringLiteral("MESHCORE: type=grp_txt; channel=public; "
                                     "text=Hello group; ts=1700000300");
        QByteArray frame;
        QString summary, err;
        REQUIRE(Packet::buildFrameFromCommand(cmd, frame, summary, err),
                "grp_txt public builds");
        REQUIRE(summary.contains("grp_txt"), "grp_txt summary");
    }

    // ---- ACK ----
    {
        const QString cmd = QStringLiteral("MESHCORE: type=ack; msg_hash=deadbeef");
        QByteArray frame;
        QString summary, err;
        REQUIRE(Packet::buildFrameFromCommand(cmd, frame, summary, err),
                "ack command builds");
        REQUIRE(frame.size() == 1 + 1 + 4, "ack exact size");
        REQUIRE(frame.mid(2, 4) == fromHex("deadbeef"), "ack command payload");
    }

    // ---- error cases ----
    {
        QByteArray frame;
        QString summary, err;
        REQUIRE(!Packet::buildFrameFromCommand("MESHCORE: name=foo", frame, summary, err),
                "missing type rejected");
        REQUIRE(err.contains("type"), "error mentions type");
    }
    {
        QByteArray frame;
        QString summary, err;
        REQUIRE(!Packet::buildFrameFromCommand("MESHCORE: type=advert; seed=00",
                                               frame, summary, err),
                "short seed rejected");
        REQUIRE(err.contains("seed"), "error mentions seed");
    }

    // ---- deriveTxRadioSettings ----
    {
        TxRadioSettings settings;
        QString err;
        REQUIRE(Packet::deriveTxRadioSettings(
                    "MESHCORE: type=advert; sf=8; bw=62500; cr=8; sync=0x12; freq=869.618M",
                    settings, err),
                "deriveTxRadioSettings parses");
        REQUIRE(settings.spreadFactor == 8, "sf=8 applied");
        REQUIRE(settings.bandwidthHz == 62500, "bw=62500 applied");
        REQUIRE(settings.parityBits == 4, "cr=8 -> parity=4");
        REQUIRE(settings.syncWord == 0x12, "sync=0x12 applied");
        REQUIRE(settings.centerFrequencyHz == 869618000, "freq=869.618M applied");
        REQUIRE(settings.hasCommand, "hasCommand set");
        REQUIRE(settings.hasLoRaParams, "hasLoRaParams set");
        REQUIRE(settings.hasCenterFrequency, "hasCenterFrequency set");
        REQUIRE(settings.preambleChirps == 32, "SF8 derives preamble 32");
    }
    {
        TxRadioSettings settings;
        QString err;
        REQUIRE(Packet::deriveTxRadioSettings("Hello world", settings, err),
                "non-command -> defaults OK");
        REQUIRE(settings.bandwidthHz == kDefaultBandwidthHz, "default BW");
        REQUIRE(settings.spreadFactor == kDefaultSpreadFactor, "default SF");
        REQUIRE(settings.parityBits == kDefaultParityBits, "default parity");
        REQUIRE(settings.preambleChirps == kDefaultPreambleChirps,
                "default preamble matches SF8 firmware (32)");
    }
    {
        TxRadioSettings settings;
        QString err;
        REQUIRE(Packet::deriveTxRadioSettings(
                    "MESHCORE:preset=EU_NARROW;region=EU_868;channel_num=1",
                    settings, err),
                "MESHCORE preset derives");
        REQUIRE(settings.spreadFactor == 8, "EU_NARROW SF8");
        REQUIRE(settings.preambleChirps == 32, "SF8 preamble 32");
        REQUIRE(settings.hasCenterFrequency, "preset frequency set");
    }
    {
        TxRadioSettings settings;
        QString err;
        REQUIRE(Packet::deriveTxRadioSettings(
                    "MESHCORE:preset=EU_LONG_RANGE;region=EU_868;channel_num=1",
                    settings, err),
                "MESHCORE long-range preset derives");
        REQUIRE(settings.spreadFactor == 11, "EU_LONG_RANGE SF11");
        REQUIRE(settings.preambleChirps == 16, "SF11 preamble 16");
    }
    {
        TxRadioSettings settings;
        QString err;
        REQUIRE(Packet::deriveTxRadioSettings(
                    "MESHCORE:preset=EU_NARROW;sf=11",
                    settings, err),
                "preset plus sf override derives");
        REQUIRE(settings.spreadFactor == 11, "sf override applied");
        REQUIRE(settings.preambleChirps == 16, "preamble follows final SF");
    }
    {
        TxRadioSettings settings;
        QString err;
        REQUIRE(Packet::deriveTxRadioSettings("MESHCORE: type=advert; sf=11", settings, err),
                "sf-only command derives");
        REQUIRE(settings.spreadFactor == 11, "sf-only override applied");
        REQUIRE(settings.preambleChirps == 16, "SF11 without preset derives preamble 16");
    }
    {
        TxRadioSettings settings;
        QString err;
        REQUIRE(Packet::deriveTxRadioSettings("MESHCORE: type=advert; sf=7", settings, err),
                "SF7 command derives");
        REQUIRE(settings.preambleChirps == 32, "SF7 derives preamble 32");
    }
    {
        TxRadioSettings settings;
        QString err;
        REQUIRE(Packet::deriveTxRadioSettings(
                    "MESHCORE: type=advert; sf=11; preamble=8", settings, err),
                "explicit preamble override");
        REQUIRE(settings.preambleChirps == 8, "explicit preamble wins over SF derivation");
    }
}

QString findField(const modemmeshcore::DecodeResult& r, const QString& path)
{
    for (const auto& f : r.fields) {
        if (f.path == path) return f.value;
    }
    return QString();
}

void testRoundtripDecode()
{
    using namespace modemmeshcore;
    namespace b = modemmeshcore::builders;

    const QByteArray seedA = fromHex("0102030405060708090a0b0c0d0e0f10"
                                     "111213141516171819""1a1b1c1d1e1f20");
    const QByteArray seedB = fromHex("a1a2a3a4a5a6a7a8a9aaabacadaeafb0"
                                     "b1b2b3b4b5b6b7b8b9babbbcbdbebfc0");
    const QByteArray pubA = detail::derivePubKey(seedA);
    const QByteArray pubB = detail::derivePubKey(seedB);

    // ---- ADVERT round-trip ----
    {
        b::AdvertOptions o;
        o.timestamp = 1700001000U;
        o.name = "NodeA";
        o.routeType = RouteFlood;
        const QByteArray pkt = b::buildAdvert(seedA, pubA, o);
        REQUIRE(!pkt.isEmpty(), "advert built");

        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r), "advert decoded");
        REQUIRE(r.isFrame, "advert isFrame");
        REQUIRE(r.payloadType == PayloadAdvert, "advert payloadType=Advert");
        REQUIRE(r.dataDecoded, "advert dataDecoded");
        REQUIRE(findField(r, "advert.pubkey") == QString::fromLatin1(pubA.toHex()),
                "advert.pubkey roundtrip");
        REQUIRE(findField(r, "advert.timestamp") == "1700001000",
                "advert.timestamp roundtrip");
        REQUIRE(findField(r, "advert.name") == "NodeA", "advert.name roundtrip");
        REQUIRE(findField(r, "advert.signature_valid") == "true",
                "advert signature verifies");
    }

    // ---- TXT_MSG round-trip A -> B (B's identity + A as contact) ----
    {
        b::TxtMsgOptions o;
        o.timestamp = 1700002000U;
        o.routeType = RouteDirect;
        const QByteArray text = QByteArray("Hello B from A");
        const QByteArray pkt = b::buildTxtMsg(seedA, pubB, text, o);
        REQUIRE(!pkt.isEmpty(), "txt_msg built A->B");

        const QString keys = QString("identity=") + QString::fromLatin1(seedB.toHex())
                           + "; contact:alice=" + QString::fromLatin1(pubA.toHex());
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "txt_msg decoded");
        REQUIRE(r.payloadType == PayloadTxt, "txt_msg payloadType=Txt");
        REQUIRE(r.decrypted, "txt_msg decrypted");
        REQUIRE(findField(r, "txt.text") == text, "txt.text roundtrip");
        REQUIRE(findField(r, "txt.sender_name") == "alice", "txt.sender_name");
        REQUIRE(r.keyLabel == "contact:alice", "txt keyLabel");
    }

    // Wrong-key path: B has a key list with no matching contact
    {
        const QByteArray text = QByteArray("Hello");
        b::TxtMsgOptions o;
        o.timestamp = 1700002001U;
        const QByteArray pkt = b::buildTxtMsg(seedA, pubB, text, o);

        const QString keys = QString("identity=") + QString::fromLatin1(seedB.toHex());
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "txt_msg envelope decoded");
        REQUIRE(!r.decrypted, "txt_msg not decrypted (no matching contact)");
    }

    // ---- GRP_TXT round-trip ----
    {
        const QByteArray psk = b::publicChannelPsk();
        const b::GroupChannel pub = b::GroupChannel::fromPsk("public", psk);
        b::GrpTxtOptions o;
        o.timestamp = 1700003000U;
        const QByteArray text = QByteArray("Public group test");
        const QByteArray pkt = b::buildGrpTxt(pub, text, o);
        REQUIRE(!pkt.isEmpty(), "grp_txt built");

        const QString keys = "channel:public=public";
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "grp_txt decoded");
        REQUIRE(r.payloadType == PayloadGrpTxt, "grp_txt payloadType=GrpTxt");
        REQUIRE(r.decrypted, "grp_txt decrypted");
        REQUIRE(findField(r, "grp.text") == text, "grp.text roundtrip");
        REQUIRE(findField(r, "grp.channel") == "public", "grp.channel matches");
    }

    // ---- ANON_REQ round-trip ----
    {
        const QByteArray data = QByteArray("anon-payload");
        b::AnonReqOptions o;
        o.timestamp = 1700004000U;
        const QByteArray pkt = b::buildAnonReq(seedA, pubB, data, o);
        const QString keys = QString("identity=") + QString::fromLatin1(seedB.toHex());
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "anon_req decoded");
        REQUIRE(r.payloadType == PayloadAnonReq, "anon_req payloadType=AnonReq");
        REQUIRE(r.decrypted, "anon_req decrypted");
        REQUIRE(findField(r, "anon.text") == QString::fromUtf8(data), "anon.text roundtrip");
    }

    // ---- ACK round-trip ----
    {
        const QByteArray msgHash = fromHex("cafebabe");
        b::AckOptions o;
        const QByteArray pkt = b::buildAck(msgHash, o);
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r), "ack decoded");
        REQUIRE(r.payloadType == PayloadAck, "ack payloadType=Ack");
        REQUIRE(r.dataDecoded, "ack dataDecoded");
        REQUIRE(findField(r, "ack.msg_hash") == "cafebabe", "ack.msg_hash roundtrip");
        REQUIRE(findField(r, "ack.extra_hex").isEmpty(), "ack no extra when 4 bytes");
        REQUIRE(r.summary == "MESHCORE RX|ack hash=cafebabe", "ack summary");

        // Extended 6-byte ack hash (flood TXT_MSG ack: crc + attempt + random)
        const QByteArray extPkt = b::buildAck(fromHex("cafebabe07aa"), o);
        DecodeResult rx;
        REQUIRE(Packet::decodeFrame(extPkt, rx), "extended ack decoded");
        REQUIRE(findField(rx, "ack.msg_hash") == "cafebabe", "extended ack msg_hash");
        REQUIRE(findField(rx, "ack.extra_hex") == "07aa", "extended ack extra_hex");
        REQUIRE(rx.summary == "MESHCORE RX|ack hash=cafebabe extra=07aa", "extended ack summary");

        // Truncated ack (3 bytes): envelope only
        const QByteArray shortPkt = b::buildWirePacket(
            b::makeHeader(RouteDirect, PayloadAck), fromHex("cafeba"));
        DecodeResult rs;
        REQUIRE(Packet::decodeFrame(shortPkt, rs), "short ack envelope decoded");
        REQUIRE(rs.isFrame, "short ack isFrame");
        REQUIRE(!rs.dataDecoded, "short ack dataDecoded=false");
    }

    // ---- validateKeySpecList ----
    {
        QString err; int n = -1;
        const QString good = QString("identity=") + QString::fromLatin1(seedA.toHex())
                           + "; channel:public=public";
        REQUIRE(Packet::validateKeySpecList(good, err, &n), "valid key list");
        REQUIRE(n == 2, "valid key list count = 2");

        REQUIRE(!Packet::validateKeySpecList("identity=ff", err, &n),
                "short identity rejected");
        REQUIRE(!Packet::validateKeySpecList("", err, &n), "empty rejected");
    }
}

void testCliCommandTxtType()
{
    using namespace modemmeshcore;
    namespace b = modemmeshcore::builders;

    const QByteArray seedA = fromHex("0102030405060708090a0b0c0d0e0f10"
                                     "111213141516171819" "1a1b1c1d1e1f20");
    const QByteArray seedB = fromHex("a1a2a3a4a5a6a7a8a9aaabacadaeafb0"
                                     "b1b2b3b4b5b6b7b8b9babbbcbdbebfc0");
    const QByteArray pubA = detail::derivePubKey(seedA);
    const QByteArray pubB = detail::derivePubKey(seedB);

    // GRP_TXT with txt_type 3 (TXT_TYPE_CLI_COMMAND, fw 1.18)
    {
        const b::GroupChannel pub = b::GroupChannel::fromPsk("public", b::publicChannelPsk());
        b::GrpTxtOptions o;
        o.timestamp = 1700005000U;
        o.txtType = b::TxtTypeCliCommand;
        const QByteArray pkt = b::buildGrpTxt(pub, QByteArray("status"), o);
        REQUIRE(!pkt.isEmpty(), "grp_txt txt_type=3 built");
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, "channel:public=public"),
                "grp_txt txt_type=3 decoded");
        REQUIRE(r.decrypted, "grp_txt txt_type=3 decrypted");
        REQUIRE(findField(r, "grp.txt_type") == "cli_command",
                "grp.txt_type names cli_command");
    }

    // TXT_MSG with txt_type 3
    {
        b::TxtMsgOptions o;
        o.timestamp = 1700005001U;
        o.routeType = RouteDirect;
        o.txtType = b::TxtTypeCliCommand;
        const QByteArray pkt = b::buildTxtMsg(seedA, pubB, QByteArray("status"), o);
        const QString keys = QString("identity=") + QString::fromLatin1(seedB.toHex())
                           + "; contact:alice=" + QString::fromLatin1(pubA.toHex());
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "txt_msg txt_type=3 decoded");
        REQUIRE(r.decrypted, "txt_msg txt_type=3 decrypted");
        REQUIRE(findField(r, "txt.txt_type") == "cli_command",
                "txt.txt_type names cli_command");
    }
}

// Build a peer-to-peer encrypted datagram (REQ / RESPONSE / TXT_MSG envelope):
// [header][path_len=0][dest_hash(1)][src_hash(1)][MAC(2)][ciphertext].
QByteArray buildPeerDatagram(const QByteArray& seedSender,
                             const QByteArray& destPub,
                             uint8_t payloadType,
                             const QByteArray& plaintext,
                             uint8_t routeType = modemmeshcore::RouteDirect)
{
    using namespace modemmeshcore;
    const QByteArray pubSender = detail::derivePubKey(seedSender);
    const QByteArray secret = detail::sharedSecret(seedSender, destPub);
    QByteArray body;
    body.append(destPub.left(1));
    body.append(pubSender.left(1));
    body.append(detail::encryptThenMac(secret, plaintext));
    return builders::buildWirePacket(
        builders::makeHeader(routeType, payloadType), body);
}

void testReqResponseDecode()
{
    using namespace modemmeshcore;

    const QByteArray seedA = fromHex("0102030405060708090a0b0c0d0e0f10"
                                     "111213141516171819" "1a1b1c1d1e1f20");
    const QByteArray seedB = fromHex("a1a2a3a4a5a6a7a8a9aaabacadaeafb0"
                                     "b1b2b3b4b5b6b7b8b9babbbcbdbebfc0");
    const QByteArray pubA = detail::derivePubKey(seedA);
    const QByteArray pubB = detail::derivePubKey(seedB);
    const QString keys = QString("identity=") + QString::fromLatin1(seedB.toHex())
                       + "; contact:alice=" + QString::fromLatin1(pubA.toHex());

    // ---- REQ: telemetry request (ts + req_type 0x03 + inverse perm mask 0xfe) ----
    {
        QByteArray pt;
        pt.append(fromHex("70085465"));   // 1700006000 LE
        pt.append(fromHex("03fe"));
        const QByteArray pkt = buildPeerDatagram(seedA, pubB, PayloadReq, pt);
        REQUIRE(!pkt.isEmpty(), "req built");

        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "req decoded");
        REQUIRE(r.payloadType == PayloadReq, "req payloadType=Req");
        REQUIRE(r.decrypted, "req decrypted");
        REQUIRE(findField(r, "req.dest_hash") == QString::fromLatin1(pubB.left(1).toHex()),
                "req.dest_hash");
        REQUIRE(findField(r, "req.src_hash") == QString::fromLatin1(pubA.left(1).toHex()),
                "req.src_hash");
        REQUIRE(findField(r, "req.timestamp") == "1700006000", "req.timestamp");
        REQUIRE(findField(r, "req.sender_pubkey") == QString::fromLatin1(pubA.toHex()),
                "req.sender_pubkey");
        REQUIRE(findField(r, "req.sender_name") == "alice", "req.sender_name");
        REQUIRE(findField(r, "req.data_hex") == "03fe", "req.data_hex");
        REQUIRE(findField(r, "req.text").isEmpty(), "req.text omitted for binary blob");
        REQUIRE(r.keyLabel == "contact:alice", "req keyLabel");
        REQUIRE(r.summary == "MESHCORE RX|req from=alice ts=1700006000 len=2",
                "req summary");
    }

    // ---- REQ with printable blob ----
    {
        QByteArray pt;
        pt.append(fromHex("01000000"));
        pt.append(QByteArray("ping"));
        const QByteArray pkt = buildPeerDatagram(seedA, pubB, PayloadReq, pt);
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "req text decoded");
        REQUIRE(r.decrypted, "req text decrypted");
        REQUIRE(findField(r, "req.data_hex") == "70696e67", "req text data_hex");
        REQUIRE(findField(r, "req.text") == "ping", "req.text for printable blob");
    }

    // ---- REQ with non-BMP printable text ----
    {
        QByteArray pt;
        pt.append(fromHex("02000000"));
        pt.append(QString::fromUtf8("ok \xF0\x9F\x90\x9F").toUtf8());
        const QByteArray pkt = buildPeerDatagram(seedA, pubB, PayloadReq, pt);
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "req emoji decoded");
        REQUIRE(r.decrypted, "req emoji decrypted");
        REQUIRE(findField(r, "req.text") == QString::fromUtf8("ok \xF0\x9F\x90\x9F"),
                "req.text keeps non-BMP text");
    }

    // ---- RESPONSE: tag (4 LE) + reply blob ----
    {
        QByteArray pt;
        pt.append(fromHex("70085465"));
        pt.append(QByteArray("OK"));
        const QByteArray pkt = buildPeerDatagram(seedA, pubB, PayloadResp, pt);
        REQUIRE(!pkt.isEmpty(), "response built");

        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "response decoded");
        REQUIRE(r.payloadType == PayloadResp, "response payloadType=Resp");
        REQUIRE(r.decrypted, "response decrypted");
        REQUIRE(findField(r, "resp.dest_hash") == QString::fromLatin1(pubB.left(1).toHex()),
                "resp.dest_hash");
        REQUIRE(findField(r, "resp.src_hash") == QString::fromLatin1(pubA.left(1).toHex()),
                "resp.src_hash");
        REQUIRE(findField(r, "resp.tag") == "1700006000", "resp.tag");
        REQUIRE(findField(r, "resp.sender_pubkey") == QString::fromLatin1(pubA.toHex()),
                "resp.sender_pubkey");
        REQUIRE(findField(r, "resp.sender_name") == "alice", "resp.sender_name");
        REQUIRE(findField(r, "resp.data_hex") == "4f4b", "resp.data_hex");
        REQUIRE(findField(r, "resp.text") == "OK", "resp.text for printable blob");
        REQUIRE(r.keyLabel == "contact:alice", "resp keyLabel");
        REQUIRE(r.summary == "MESHCORE RX|resp from=alice tag=1700006000 len=2",
                "resp summary");
    }

    // ---- Wrong key: envelope only, not decrypted ----
    {
        QByteArray pt;
        pt.append(fromHex("01000000"));
        pt.append(fromHex("03fe"));
        const QByteArray pkt = buildPeerDatagram(seedA, pubB, PayloadReq, pt);
        const QString noContact = QString("identity=") + QString::fromLatin1(seedB.toHex());
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, noContact), "req wrong-key envelope decoded");
        REQUIRE(!r.decrypted, "req not decrypted without contact");
        REQUIRE(findField(r, "req.dest_hash") == QString::fromLatin1(pubB.left(1).toHex()),
                "req wrong-key dest_hash");
        REQUIRE(findField(r, "req.data_hex").isEmpty(), "req wrong-key no data");
    }

    // ---- Truncated body (1 byte short of MAC + block): envelope only, no crash ----
    {
        QByteArray pt;
        pt.append(fromHex("01000000"));
        pt.append(QByteArray("OK"));
        QByteArray pkt = buildPeerDatagram(seedA, pubB, PayloadResp, pt);
        pkt.chop(1);
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "short response decoded as envelope");
        REQUIRE(r.isFrame, "short response isFrame");
        REQUIRE(r.payloadType == PayloadResp, "short response payloadType=Resp");
        REQUIRE(!r.dataDecoded, "short response dataDecoded=false");
        REQUIRE(!r.decrypted, "short response not decrypted");
        REQUIRE(findField(r, "resp.data_hex").isEmpty(), "short response no data fields");
    }
}

QByteArray buildGroupDatagram(const modemmeshcore::builders::GroupChannel& channel,
                              uint8_t payloadType,
                              const QByteArray& plaintext,
                              uint8_t routeType = modemmeshcore::RouteFlood)
{
    using namespace modemmeshcore;
    QByteArray body;
    body.append(channel.hash);
    body.append(detail::encryptThenMac(channel.secret, plaintext));
    return builders::buildWirePacket(builders::makeHeader(routeType, payloadType), body);
}

void testGrpDataDecode()
{
    using namespace modemmeshcore;
    namespace b = modemmeshcore::builders;

    const b::GroupChannel pub = b::GroupChannel::fromPsk("public", b::publicChannelPsk());
    const QString keys = "channel:public=public";

    // CayenneLPP: ch1 temperature 15.1C, ch1 voltage 4.20V, ch1 humidity 64.0%
    const QByteArray lpp = fromHex("01670097"   // temperature 0x0097 = 151 / 10
                                   "017401a4"   // voltage 0x01a4 = 420 / 100
                                   "016880");   // humidity 0x80 = 128 / 2
    REQUIRE(lpp.size() == 11, "lpp fixture is 11 bytes");

    // ---- GRP_DATA (0x06): [channel_hash][MAC][enc], plaintext [type(2 LE)][len][blob] ----
    {
        QByteArray pt;
        pt.append(fromHex("0001"));   // data_type 0x0100 LE
        pt.append(static_cast<char>(lpp.size()));
        pt.append(lpp);
        const QByteArray pkt = buildGroupDatagram(pub, PayloadGrpData, pt);
        REQUIRE(!pkt.isEmpty(), "grp_data built");

        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "grp_data decoded");
        REQUIRE(r.payloadType == PayloadGrpData, "grp_data payloadType=GrpData");
        REQUIRE(r.decrypted, "grp_data decrypted");
        REQUIRE(findField(r, "grp.channel_hash") == QString::fromLatin1(pub.hash.toHex()),
                "grp_data channel_hash");
        REQUIRE(findField(r, "grp.channel") == "public", "grp_data channel name");
        REQUIRE(findField(r, "grp.data_type") == "256", "grp_data type");
        REQUIRE(findField(r, "grp.data_len") == "11", "grp_data len");
        REQUIRE(findField(r, "grp.data_hex") == QString::fromLatin1(lpp.toHex()),
                "grp_data data_hex");
        REQUIRE(findField(r, "telemetry.1.temperature") == "15.1", "telemetry temperature");
        REQUIRE(findField(r, "telemetry.1.voltage") == "4.20", "telemetry voltage");
        REQUIRE(findField(r, "telemetry.1.humidity") == "64.0", "telemetry humidity");
        REQUIRE(r.keyLabel == "channel:public", "grp_data keyLabel");
        REQUIRE(r.summary == "MESHCORE RX|grp_data channel=public type=256 len=11",
                "grp_data summary");
    }

    // ---- GRP_DATA data_len larger than decrypted blob: clamp, no over-read ----
    {
        QByteArray pt;
        pt.append(fromHex("0001"));
        pt.append(static_cast<char>(0x20)); // declared 32 > available
        pt.append(lpp);
        const QByteArray pkt = buildGroupDatagram(pub, PayloadGrpData, pt);
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "grp_data oversized len decoded");
        REQUIRE(r.decrypted, "grp_data oversized len decrypted");
        // plaintext padded to 16-byte block: 3 + 11 = 14 -> 16, so 13 bytes available
        REQUIRE(findField(r, "grp.data_len") == "13", "grp_data len clamped");
        REQUIRE(findField(r, "grp.data_hex").startsWith(QString::fromLatin1(lpp.toHex())),
                "grp_data clamped hex keeps blob prefix");
    }

    // ---- GRP_DATA with unknown CayenneLPP entry after a known one ----
    {
        const QByteArray mixed = fromHex("01670097"   // temperature 15.1C
                                         "0163ff");  // type 0x63 unknown
        QByteArray pt;
        pt.append(fromHex("0001"));
        pt.append(static_cast<char>(mixed.size()));
        pt.append(mixed);
        const QByteArray pkt = buildGroupDatagram(pub, PayloadGrpData, pt);
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "grp_data unknown type decoded");
        REQUIRE(r.decrypted, "grp_data unknown type decrypted");
        REQUIRE(findField(r, "telemetry.1.temperature") == "15.1",
                "grp_data known entry kept");
        REQUIRE(findField(r, "telemetry.1.raw") == "ff", "grp_data unknown entry raw hex");
    }

    // ---- GRP_DATA wrong key: envelope only ----
    {
        QByteArray pt;
        pt.append(fromHex("0001"));
        pt.append(static_cast<char>(lpp.size()));
        pt.append(lpp);
        const QByteArray pkt = buildGroupDatagram(pub, PayloadGrpData, pt);
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, "channel:other=00112233445566778899aabbccddeeff"),
                "grp_data wrong-key envelope decoded");
        REQUIRE(!r.decrypted, "grp_data wrong key not decrypted");
        REQUIRE(findField(r, "grp.channel_hash") == QString::fromLatin1(pub.hash.toHex()),
                "grp_data wrong-key hash");
        REQUIRE(findField(r, "grp.data_hex").isEmpty(), "grp_data wrong-key no data");
    }

    // ---- GRP_DATA truncated (1 byte short of MAC + block): envelope only ----
    {
        QByteArray pt;
        pt.append(fromHex("0001"));
        pt.append(static_cast<char>(lpp.size()));
        pt.append(lpp);
        QByteArray pkt = buildGroupDatagram(pub, PayloadGrpData, pt);
        pkt.chop(1);
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "grp_data truncated envelope decoded");
        REQUIRE(r.isFrame, "grp_data truncated isFrame");
        REQUIRE(!r.dataDecoded, "grp_data truncated dataDecoded=false");
        REQUIRE(!r.decrypted, "grp_data truncated not decrypted");
    }
}

void testResponseTelemetry()
{
    using namespace modemmeshcore;

    const QByteArray seedA = fromHex("0102030405060708090a0b0c0d0e0f10"
                                     "111213141516171819" "1a1b1c1d1e1f20");
    const QByteArray seedB = fromHex("a1a2a3a4a5a6a7a8a9aaabacadaeafb0"
                                     "b1b2b3b4b5b6b7b8b9babbbcbdbebfc0");
    const QByteArray pubA = detail::derivePubKey(seedA);
    const QByteArray pubB = detail::derivePubKey(seedB);
    const QString keys = QString("identity=") + QString::fromLatin1(seedB.toHex())
                       + "; contact:alice=" + QString::fromLatin1(pubA.toHex());

    // RESPONSE plaintext: [tag(4 LE)][CayenneLPP telemetry blob][zero padding]
    const QByteArray lpp = fromHex("01670097"   // temperature 15.1C
                                   "017401a4"   // voltage 4.20V
                                   "016880");   // humidity 64.0%
    {
        QByteArray pt;
        pt.append(fromHex("70085465"));   // tag 1700006000 LE
        pt.append(lpp);
        const QByteArray pkt = buildPeerDatagram(seedA, pubB, PayloadResp, pt);
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "telemetry response decoded");
        REQUIRE(r.decrypted, "telemetry response decrypted");
        REQUIRE(findField(r, "resp.tag") == "1700006000", "telemetry response tag");
        REQUIRE(findField(r, "resp.data_hex").startsWith(QString::fromLatin1(lpp.toHex())),
                "telemetry response data_hex");
        REQUIRE(findField(r, "telemetry.1.temperature") == "15.1",
                "response telemetry temperature");
        REQUIRE(findField(r, "telemetry.1.voltage") == "4.20",
                "response telemetry voltage");
        REQUIRE(findField(r, "telemetry.1.humidity") == "64.0",
                "response telemetry humidity");
    }

    // Non-telemetry response (login OK) must not emit telemetry fields
    {
        QByteArray pt;
        pt.append(fromHex("70085465"));
        pt.append(QByteArray("OK"));
        const QByteArray pkt = buildPeerDatagram(seedA, pubB, PayloadResp, pt);
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "non-telemetry response decoded");
        REQUIRE(r.decrypted, "non-telemetry response decrypted");
        REQUIRE(findField(r, "resp.text") == "OK", "non-telemetry response text");
        bool hasTelemetry = false;
        for (const DecodeResult::Field& f : r.fields) {
            if (f.path.startsWith("telemetry.")) hasTelemetry = true;
        }
        REQUIRE(!hasTelemetry, "non-telemetry response emits no telemetry fields");
    }
}

void testPathTraceMultiControlRaw()
{
    using namespace modemmeshcore;
    namespace b = modemmeshcore::builders;

    const QByteArray seedA = fromHex("0102030405060708090a0b0c0d0e0f10"
                                     "111213141516171819" "1a1b1c1d1e1f20");
    const QByteArray seedB = fromHex("a1a2a3a4a5a6a7a8a9aaabacadaeafb0"
                                     "b1b2b3b4b5b6b7b8b9babbbcbdbebfc0");
    const QByteArray pubA = detail::derivePubKey(seedA);
    const QByteArray pubB = detail::derivePubKey(seedB);
    const QString keys = QString("identity=") + QString::fromLatin1(seedB.toHex())
                       + "; contact:alice=" + QString::fromLatin1(pubA.toHex());

    // ---- PATH (0x08): decrypted [path_len][path][extra_type][extra] ----
    {
        QByteArray pt;
        pt.append(static_cast<char>(0x02));      // 2 hashes, 1 byte each
        pt.append(fromHex("aabb"));
        pt.append(static_cast<char>(0x03));      // extra_type = ACK
        pt.append(fromHex("deadbeef"));          // extra
        const QByteArray pkt = buildPeerDatagram(seedA, pubB, PayloadPath, pt);
        REQUIRE(!pkt.isEmpty(), "path built");

        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "path decoded");
        REQUIRE(r.payloadType == PayloadPath, "path payloadType=Path");
        REQUIRE(r.decrypted, "path decrypted");
        REQUIRE(findField(r, "path.dest_hash") == QString::fromLatin1(pubB.left(1).toHex()),
                "path.dest_hash");
        REQUIRE(findField(r, "path.src_hash") == QString::fromLatin1(pubA.left(1).toHex()),
                "path.src_hash");
        REQUIRE(findField(r, "path.path_hex") == "aabb", "path.path_hex");
        REQUIRE(findField(r, "path.extra_hex") == "deadbeef", "path.extra_hex");
        REQUIRE(findField(r, "path.sender_name") == "alice", "path.sender_name");
        REQUIRE(r.keyLabel == "contact:alice", "path keyLabel");
        REQUIRE(r.summary == "MESHCORE RX|path from=alice hops=2 extra=4", "path summary");
    }

    // ---- PATH with empty path (path_len 0 is valid) ----
    {
        QByteArray pt;
        pt.append(static_cast<char>(0x00));      // 0 hashes
        pt.append(static_cast<char>(0x03));      // extra_type = ACK
        pt.append(fromHex("deadbeef"));
        const QByteArray pkt = buildPeerDatagram(seedA, pubB, PayloadPath, pt);
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "path empty-path decoded");
        REQUIRE(r.decrypted, "path empty-path decrypted");
        REQUIRE(findField(r, "path.path_hex").isEmpty(), "path empty-path path_hex");
        REQUIRE(findField(r, "path.extra_hex") == "deadbeef", "path empty-path extra_hex");
        REQUIRE(r.summary == "MESHCORE RX|path from=alice hops=0 extra=4",
                "path empty-path summary");
    }

    // ---- PATH bad path_len: envelope only ----
    {
        QByteArray pt;
        pt.append(static_cast<char>(0xFF));
        pt.append(fromHex("aabbcc"));
        pt.append(static_cast<char>(0x03));
        pt.append(fromHex("deadbeef"));
        const QByteArray pkt = buildPeerDatagram(seedA, pubB, PayloadPath, pt);
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "path bad len envelope decoded");
        REQUIRE(!r.decrypted, "path bad len not decrypted");
    }

    // ---- PATH truncated: envelope only ----
    {
        QByteArray pt;
        pt.append(static_cast<char>(0x01));
        pt.append(fromHex("aa"));
        pt.append(static_cast<char>(0x03));
        pt.append(fromHex("deadbeef"));
        QByteArray pkt = buildPeerDatagram(seedA, pubB, PayloadPath, pt);
        pkt.chop(1);
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r, keys), "path truncated envelope decoded");
        REQUIRE(r.isFrame, "path truncated isFrame");
        REQUIRE(!r.dataDecoded, "path truncated dataDecoded=false");
        REQUIRE(!r.decrypted, "path truncated not decrypted");
    }

    // ---- TRACE (0x09): unencrypted [tag(4)][auth(4)][flags(1)][hashes...] ----
    {
        QByteArray body;
        body.append(fromHex("44332211"));   // tag 0x11223344 LE
        body.append(fromHex("ddccbbaa"));   // auth 0xaabbccdd LE
        body.append(fromHex("01"));         // flags: hash size 2
        body.append(fromHex("cafebabe"));   // 2 hops x 2 bytes
        const QByteArray pkt = b::buildWirePacket(
            b::makeHeader(RouteDirect, PayloadTrace), body);
        REQUIRE(!pkt.isEmpty(), "trace built");

        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r), "trace decoded");
        REQUIRE(r.payloadType == PayloadTrace, "trace payloadType=Trace");
        REQUIRE(r.dataDecoded, "trace dataDecoded");
        REQUIRE(findField(r, "trace.tag") == "0x11223344", "trace.tag");
        REQUIRE(findField(r, "trace.auth") == "0xaabbccdd", "trace.auth");
        REQUIRE(findField(r, "trace.flags") == "0x01", "trace.flags");
        REQUIRE(findField(r, "trace.hops") == "2", "trace.hops");
        REQUIRE(findField(r, "trace.hashes_hex") == "cafebabe", "trace.hashes_hex");
        REQUIRE(r.summary == "MESHCORE RX|trace tag=0x11223344 hops=2", "trace summary");
    }

    // ---- TRACE truncated body (< 9 bytes): envelope only ----
    {
        const QByteArray pkt = b::buildWirePacket(
            b::makeHeader(RouteDirect, PayloadTrace), fromHex("44332211"));
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r), "trace truncated envelope decoded");
        REQUIRE(r.isFrame, "trace truncated isFrame");
        REQUIRE(!r.dataDecoded, "trace truncated dataDecoded=false");
        REQUIRE(findField(r, "trace.tag").isEmpty(), "trace truncated no fields");
    }

    // ---- MULTIPART (0x0A): first byte remaining<<4 | sub_type, recurse ----
    {
        QByteArray body;
        body.append(static_cast<char>(0x13));   // remaining=1, sub_type=ACK(3)
        body.append(fromHex("deadbeef"));        // ack body: 4-byte ack hash
        const QByteArray pkt = b::buildWirePacket(
            b::makeHeader(RouteDirect, PayloadMulti), body);

        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r), "multipart decoded");
        REQUIRE(r.payloadType == PayloadMulti, "multipart payloadType=Multi");
        REQUIRE(r.dataDecoded, "multipart dataDecoded");
        REQUIRE(findField(r, "multi.remaining") == "1", "multipart remaining");
        REQUIRE(findField(r, "multi.sub_type") == "3", "multipart sub_type");
        REQUIRE(findField(r, "multi.sub.ack.msg_hash") == "deadbeef",
                "multipart sub ack msg_hash");
        REQUIRE(r.summary == "MESHCORE RX|multipart remaining=1 type=3", "multipart summary");
    }

    // ---- MULTIPART depth limit: nested multipart does not recurse further ----
    {
        QByteArray inner;
        inner.append(static_cast<char>(0x13));
        inner.append(fromHex("deadbeef"));
        QByteArray body;
        body.append(static_cast<char>(0x1A));   // remaining=1, sub_type=MULTIPART(10)
        body.append(inner);
        const QByteArray pkt = b::buildWirePacket(
            b::makeHeader(RouteDirect, PayloadMulti), body);

        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r), "nested multipart decoded");
        REQUIRE(findField(r, "multi.remaining") == "1", "nested multipart outer remaining");
        REQUIRE(findField(r, "multi.sub_type") == "10", "nested multipart outer type");
        REQUIRE(findField(r, "multi.sub.multi.remaining") == "1",
                "nested multipart inner remaining");
        REQUIRE(findField(r, "multi.sub.multi.sub_type") == "3",
                "nested multipart inner type");
        REQUIRE(findField(r, "multi.sub.multi.sub.ack.msg_hash").isEmpty(),
                "nested multipart recursion bounded");
    }

    // ---- CONTROL (0x0B): raw payload ----
    {
        const QByteArray body = fromHex("8001aa");
        const QByteArray pkt = b::buildWirePacket(
            b::makeHeader(RouteDirect, PayloadCtrl), body);
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r), "control decoded");
        REQUIRE(r.payloadType == PayloadCtrl, "control payloadType=Ctrl");
        REQUIRE(r.dataDecoded, "control dataDecoded");
        REQUIRE(findField(r, "ctrl.type") == "128", "control type");
        REQUIRE(findField(r, "ctrl.hex") == "8001aa", "control hex");
        REQUIRE(r.summary == "MESHCORE RX|control type=128 len=3", "control summary");
    }

    // ---- CONTROL empty payload: envelope only ----
    {
        const QByteArray pkt = b::buildWirePacket(
            b::makeHeader(RouteDirect, PayloadCtrl), QByteArray());
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r), "empty control envelope decoded");
        REQUIRE(r.isFrame, "empty control isFrame");
        REQUIRE(!r.dataDecoded, "empty control dataDecoded=false");
    }

    // ---- RAW_CUSTOM (0x0F): raw payload ----
    {
        const QByteArray body = fromHex("deadbeef01");
        const QByteArray pkt = b::buildWirePacket(
            b::makeHeader(RouteDirect, PayloadRawCustom), body);
        DecodeResult r;
        REQUIRE(Packet::decodeFrame(pkt, r), "raw_custom decoded");
        REQUIRE(r.payloadType == PayloadRawCustom, "raw_custom payloadType=RawCustom");
        REQUIRE(r.dataDecoded, "raw_custom dataDecoded");
        REQUIRE(findField(r, "custom.hex") == "deadbeef01", "raw_custom hex");
        REQUIRE(r.summary == "MESHCORE RX|raw_custom len=5", "raw_custom summary");
    }
}

void testGoldenVectors()
{
    using namespace modemmeshcore;

    const QDir dir(QStringLiteral(MESHCORE_VECTOR_DIR));
    const QStringList files = dir.entryList(QStringList() << QStringLiteral("*.json"),
                                            QDir::Files, QDir::Name);
    REQUIRE(!files.isEmpty(), "golden vector directory has vectors");

    for (const QString& file : files)
    {
        QFile f(dir.filePath(file));
        REQUIRE(f.open(QIODevice::ReadOnly), qPrintable("open " + file));
        QJsonParseError parseErr;
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &parseErr);
        REQUIRE(parseErr.error == QJsonParseError::NoError && doc.isObject(),
                qPrintable("parse " + file));

        const QJsonObject root = doc.object();
        const QString name = root.value(QStringLiteral("name")).toString();
        const QByteArray frame = QByteArray::fromHex(
            root.value(QStringLiteral("frame_hex")).toString().toLatin1());
        const QString keys = root.value(QStringLiteral("keys")).toString();
        const QJsonObject exp = root.value(QStringLiteral("expect")).toObject();

        DecodeResult r;
        const bool ok = Packet::decodeFrame(frame, r, keys);
        REQUIRE(ok == exp.value(QStringLiteral("decode_ok")).toBool(),
                qPrintable(name + ": decode_ok"));
        REQUIRE(static_cast<int>(r.payloadType) == exp.value(QStringLiteral("payload_type")).toInt(),
                qPrintable(name + ": payload_type"));
        REQUIRE(static_cast<int>(r.payloadVer) == exp.value(QStringLiteral("payload_ver")).toInt(),
                qPrintable(name + ": payload_ver"));
        REQUIRE(static_cast<int>(r.routeType) == exp.value(QStringLiteral("route_type")).toInt(),
                qPrintable(name + ": route_type"));
        REQUIRE(r.dataDecoded == exp.value(QStringLiteral("data_decoded")).toBool(),
                qPrintable(name + ": data_decoded"));
        REQUIRE(r.decrypted == exp.value(QStringLiteral("decrypted")).toBool(),
                qPrintable(name + ": decrypted"));
        REQUIRE(r.keyLabel == exp.value(QStringLiteral("key_label")).toString(),
                qPrintable(name + ": key_label"));
        REQUIRE(r.summary == exp.value(QStringLiteral("summary")).toString(),
                qPrintable(name + ": summary"));

        QMap<QString, QString> got;
        for (const DecodeResult::Field& field : r.fields) {
            got.insert(field.path, field.value);
        }
        QMap<QString, QString> want;
        const QJsonObject expFields = exp.value(QStringLiteral("fields")).toObject();
        for (auto it = expFields.begin(); it != expFields.end(); ++it) {
            want.insert(it.key(), it.value().toString());
        }
        REQUIRE(got == want, qPrintable(name + ": fields match"));
    }
}

int main(int argc, char** argv)
{
    (void)argc;
    (void)argv;

    std::printf("modemmeshcore smoke test\n");
    std::printf("[1] testPathLenEncoding\n");
    testPathLenEncoding();
    std::printf("[2] testCryptoRoundtrip\n");
    testCryptoRoundtrip();
    std::printf("[3] testAdvertBuilder\n");
    testAdvertBuilder();
    std::printf("[4] testEncryptedBuilders\n");
    testEncryptedBuilders();
    std::printf("[5] testCommandParser\n");
    testCommandParser();
    std::printf("[6] testRoundtripDecode\n");
    testRoundtripDecode();
    std::printf("[7] testCliCommandTxtType\n");
    testCliCommandTxtType();
    std::printf("[8] testReqResponseDecode\n");
    testReqResponseDecode();
    std::printf("[9] testGrpDataDecode\n");
    testGrpDataDecode();
    std::printf("[10] testResponseTelemetry\n");
    testResponseTelemetry();
    std::printf("[11] testPathTraceMultiControlRaw\n");
    testPathTraceMultiControlRaw();
    std::printf("[12] testGoldenVectors\n");
    testGoldenVectors();
    std::printf("\nALL OK\n");
    return 0;
}
