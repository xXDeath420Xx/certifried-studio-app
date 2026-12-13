#pragma once

// The diagnostics file's filter (Task 3.4, spec 10.6). Every text file that goes into the zip passes through
// cf::scrub(text, secrets, privacyWords) first. Pure (no libobs, no Qt; Windows' own case mapping for the words) and
// linear in the text: hand-written scanners, no regular expressions (std::regex recurses and can run out of stack on a
// long log line).
//
// Removed (replaced by "[removed]"):
//   - every literal secret of at least kMinSecretLength bytes, also JSON-escaped and URL-encoded: the obs-websocket
//     password, the engine's session token, the values of Studio's secrets.json, the profiles' stream keys;
//   - user:password@ in any URL;
//   - in rtmp:// and rtmps:// URLs, everything after the app ("rtmp://host/app/<key>"): the stream key;
//   - the value after key=, key:, "key": "..." for stream keys, passwords, tokens and client secrets (kSecretKeys:
//     key, stream_key, password, server_password, passphrase, streamid, token, access_token, refresh_token, id_token,
//     bearer_token, oauth_token, auth_token, client_secret, secret, api_key, ...), quoted or not, in query strings, ini
//     lines and JSON (also JSON inside a JSON string), and Authorization / Cookie values to the end of the line;
//   - oauth:<token> (Twitch chat), Bearer <token>, OAuth <token>;
//   - Twitch (live_<digits>_<chars>), Kick (sk_...) and YouTube (xxxx-xxxx-xxxx-xxxx-xxxx) stream key shapes.
// The privacy-guard words (Studio settings tools.privacy.words) are replaced by "[private]": case-insensitively, and
// only as whole words (neither the character before nor the one after is a letter, digit or "_"); any character in a
// word is plain text (no pattern syntax). Everything else is left byte for byte, invalid UTF-8 included.

#include <cstddef>
#include <string>
#include <vector>

namespace cf {

inline constexpr const char *kScrubRemoved = "[removed]";
inline constexpr const char *kScrubPrivate = "[private]";
// Shorter literal secrets are skipped: a 3-letter "secret" would wipe ordinary words from the logs.
inline constexpr size_t kMinSecretLength = 6;
inline constexpr size_t kMaxSecretLength = 4096;
inline constexpr size_t kMaxSecrets = 512;
inline constexpr size_t kMaxPrivacyWords = 500;
inline constexpr size_t kMaxPrivacyWordBytes = 256;

std::string scrub(const std::string &text, const std::vector<std::string> &secrets,
		  const std::vector<std::string> &privacyWords);

// The Windows profile folder (C:\Users\<name>, which holds the user name) -> "%USERPROFILE%", case-insensitively, also
// with forward slashes and JSON-escaped backslashes; not when a letter, digit or "_" follows (C:\Users\alex2).
std::string scrubProfilePath(const std::string &text, const std::string &profileDirUtf8);

} // namespace cf
