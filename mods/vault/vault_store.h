// DS2Fixes, the Storage Vault page store: the text form of one stored page (docs/handoff/vault-capacity.md, stage 3a).
//
// A stored page is the engine's own byte stream of the stash Go (the same writer the party save uses, so every item field round-trips:
// docs/handoff/vault-capacity.md stage 2d), kept in a LocalJournal string as
//     v1|<raw length>|<crc32 of the raw bytes, 8 hex digits>|<base64 of a zlib stream>
// Text, because the journal is C-string based and a journal string comes back from every save with extra NULs at its end.
#pragma once
#include <string>
#include <vector>

namespace vault {

// The journal text for `n` raw bytes. The zlib stream uses the fixed Huffman code and a 32 KB window (any zlib can read it).
std::string Encode(const unsigned char* data, size_t n);

// The raw bytes of a journal text. Reading stops at the first NUL (the game appends one per save and load). False when the header,
// the length or the checksum do not fit, or the stream is damaged: `raw` is then empty.
bool Decode(const char* text, std::vector<unsigned char>& raw);

}  // namespace vault
