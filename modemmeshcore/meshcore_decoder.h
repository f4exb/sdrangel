///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Tom Hensel <code@jitter.eu>                                //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
//                                                                               //
// MeshCore wire-packet decoder. Inverse of meshcore_builders. Wire layouts      //
// follow MeshCore firmware (https://github.com/ripplebiz/MeshCore, MIT) and     //
// meshcore_py (https://github.com/meshcore-dev/meshcore_py, MIT).               //
///////////////////////////////////////////////////////////////////////////////////

#ifndef MODEMMESHCORE_MESHCORE_DECODER_H_
#define MODEMMESHCORE_MESHCORE_DECODER_H_

#include <QByteArray>
#include <QString>
#include <QVector>

#include "export.h"
#include "meshcorepacket.h"

namespace modemmeshcore
{
namespace decoder
{

// Parsed envelope header (fields populated from the first 1+optional-4+1+N
// bytes on the wire).
struct ParsedHeader
{
    uint8_t routeType = 0;
    uint8_t payloadType = 0;
    uint8_t version = 0;
    bool hasTransport = false;
    int pathLenByte = 0;          // raw path_len byte
    int payloadOffset = 0;        // byte offset into the wire packet at which
                                  // the payload-type-specific body begins
};

// Returns true on success, false if the wire packet is too short or
// malformed. Populates hdr.
MODEMMESHCORE_API bool parseHeader(const QByteArray& wire, ParsedHeader& hdr);

// Key spec list — the keys an operator has loaded for the RX side. Used by
// Packet::decodeFrame to trial-decrypt incoming encrypted frames.
//
// String format (case-insensitive keys, semicolon-separated entries):
//   identity=<hex64>                   our 32-byte Ed25519 seed
//   contact:<name>=<hex64>             a known peer's 32-byte Ed25519 pubkey
//   channel:<name>=<hex16|hex32|name=public>   a group channel PSK
//
// Example:
//   identity=01..20; contact:alice=ab..cd; channel:public=8b3387e9...cd72
struct KeySpec
{
    enum Kind { Identity, Contact, Channel };
    Kind kind = Identity;
    QString name;        // identifier (empty for Identity, non-empty for Contact/Channel)
    QByteArray data;     // raw bytes
};

// Parse the key spec list. Returns true on success. Sets error on failure.
// If validateOnly, don't store data into outKeys.
MODEMMESHCORE_API bool parseKeySpecList(
    const QString& spec,
    QVector<KeySpec>& outKeys,
    QString& error,
    bool validateOnly = false);

// ---- per-payload decoders -----------------------------------------------------

// ADVERT (no key needed). Populates fields:
//   advert.pubkey  (hex)
//   advert.timestamp
//   advert.flags
//   advert.name (if HasName flag set)
//   advert.lat / advert.lon (if HasLocation flag set)
//   advert.signature_valid (Ed25519 verify)
MODEMMESHCORE_API bool decodeAdvert(const QByteArray& wire, const ParsedHeader& hdr, DecodeResult& out);

// ACK (no key needed). Firmware payload is the ack hash (4 bytes CRC, plus an
// optional extended attempt/random tail on flood). Populates:
//   ack.msg_hash  (hex 4 bytes)
//   ack.extra_hex (hex remainder when present)
MODEMMESHCORE_API bool decodeAck(const QByteArray& wire, const ParsedHeader& hdr, DecodeResult& out);

// TXT_MSG. Trial-decrypts against (identity, contact pubkey) pairs.
//   On success: txt.text, txt.sender_pubkey (hex), txt.timestamp, txt.txt_type
//   Always populates: txt.dest_hash, txt.src_hash
MODEMMESHCORE_API bool decodeTxtMsg(const QByteArray& wire,
                                    const ParsedHeader& hdr,
                                    const QVector<KeySpec>& keys,
                                    DecodeResult& out);

// GRP_TXT. Trial-decrypts against channel PSKs.
//   On success: grp.text, grp.channel, grp.timestamp, grp.txt_type
//   Always: grp.channel_hash
MODEMMESHCORE_API bool decodeGrpTxt(const QByteArray& wire,
                                    const ParsedHeader& hdr,
                                    const QVector<KeySpec>& keys,
                                    DecodeResult& out);

// REQ. Trial-decrypts against (identity, contact pubkey) pairs.
//   Always: req.dest_hash, req.src_hash
//   On success: req.timestamp (4 LE), req.sender_pubkey, req.sender_name,
//               req.data_hex (ciphertext block zero padding trimmed; a payload
//               ending in 0x00 is indistinguishable from padding),
//               req.text (only when printable UTF-8)
MODEMMESHCORE_API bool decodeReq(const QByteArray& wire,
                                 const ParsedHeader& hdr,
                                 const QVector<KeySpec>& keys,
                                 DecodeResult& out);

// RESPONSE. Same envelope and key handling as REQ; the leading 4 bytes of the
// plaintext are the request tag echoed back by the responder.
//   Always: resp.dest_hash, resp.src_hash
//   On success: resp.tag (4 LE), resp.sender_pubkey, resp.sender_name,
//               resp.data_hex, resp.text (only when printable UTF-8) plus
//               telemetry.<channel>.<name> when the blob is CayenneLPP
MODEMMESHCORE_API bool decodeResponse(const QByteArray& wire,
                                      const ParsedHeader& hdr,
                                      const QVector<KeySpec>& keys,
                                      DecodeResult& out);

// GRP_DATA. Trial-decrypts against channel PSKs. Plaintext is
// [data_type(2 LE)][data_len(1)][blob].
//   Always: grp.channel_hash
//   On success: grp.channel, grp.data_type, grp.data_len, grp.data_hex plus
//               telemetry.<channel>.<name> for a CayenneLPP blob
MODEMMESHCORE_API bool decodeGrpData(const QByteArray& wire,
                                     const ParsedHeader& hdr,
                                     const QVector<KeySpec>& keys,
                                     DecodeResult& out);

// ANON_REQ. Decrypts using identity + sender pubkey embedded in the packet.
//   On success: anon.text/data, anon.sender_pubkey, anon.timestamp
//   Always: anon.dest_hash
MODEMMESHCORE_API bool decodeAnonReq(const QByteArray& wire,
                                     const ParsedHeader& hdr,
                                     const QVector<KeySpec>& keys,
                                     DecodeResult& out);

// PATH. Trial-decrypts against (identity, contact pubkey) pairs. Plaintext is
// [path_len(1)][path hashes][extra_type(1)][extra].
//   Always: path.dest_hash, path.src_hash
//   On success: path.path_hex, path.extra_hex, path.sender_pubkey,
//               path.sender_name
MODEMMESHCORE_API bool decodePath(const QByteArray& wire,
                                  const ParsedHeader& hdr,
                                  const QVector<KeySpec>& keys,
                                  DecodeResult& out);

// TRACE. Unencrypted [tag(4 LE)][auth(4 LE)][flags(1)][hashes...].
//   trace.tag, trace.auth, trace.flags, trace.hops, trace.hashes_hex
MODEMMESHCORE_API bool decodeTrace(const QByteArray& wire,
                                   const ParsedHeader& hdr,
                                   DecodeResult& out);

// MULTIPART. First payload byte is remaining<<4 | sub_type; the remainder is
// a sub-payload decoded with the parent header and an empty path (one level
// deep). Fields: multi.remaining, multi.sub_type, multi.sub.<sub field>.
MODEMMESHCORE_API bool decodeMulti(const QByteArray& wire,
                                   const ParsedHeader& hdr,
                                   const QVector<KeySpec>& keys,
                                   DecodeResult& out,
                                   int depth = 0);

// CONTROL. Raw payload; first byte is the control type.
//   ctrl.type, ctrl.hex
MODEMMESHCORE_API bool decodeControl(const QByteArray& wire,
                                     const ParsedHeader& hdr,
                                     DecodeResult& out);

// RAW_CUSTOM. Raw payload.
//   custom.hex
MODEMMESHCORE_API bool decodeRawCustom(const QByteArray& wire,
                                       const ParsedHeader& hdr,
                                       DecodeResult& out);

// ---- frame entry point --------------------------------------------------------

// Decode a complete wire frame using already-parsed keys. Depth 0 is a
// top-level frame; MULTIPART recursion passes depth 1 (no further recursion).
MODEMMESHCORE_API bool decodeWireFrame(const QByteArray& frame,
                                       DecodeResult& result,
                                       const QVector<KeySpec>& keys,
                                       int depth = 0);

} // namespace decoder
} // namespace modemmeshcore

#endif // MODEMMESHCORE_MESHCORE_DECODER_H_
