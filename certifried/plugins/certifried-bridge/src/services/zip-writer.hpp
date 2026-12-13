#pragma once

// A minimal zip writer for the diagnostics file (Task 3.4): entries are stored (no compression; the files are a few MB
// of text), names are UTF-8 (general purpose flag bit 11), CRC-32 as PKWARE's APPNOTE says. No zip64: the writer refuses
// an entry, or a whole archive, that would need it. Pure (no Windows, no Qt); the bytes go to a sink.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace cf {

uint32_t crc32(const void *data, size_t size, uint32_t crc = 0);

// MS-DOS date and time fields (local time; 2-second resolution; years 1980-2107).
uint16_t dosTime(int hour, int minute, int second);
uint16_t dosDate(int year, int month, int day);

// A safe entry name: 1-255 bytes, '/' separated, no leading '/', no '\', ':', control characters or "." / ".." parts.
bool zipNameOk(const std::string &name);

class ZipWriter {
public:
	using Sink = std::function<bool(const char *data, size_t size)>;
	static constexpr size_t kMaxEntries = 1000;
	static constexpr uint64_t kMaxEntryBytes = 512ull * 1024 * 1024;
	static constexpr uint64_t kMaxArchiveBytes = 0xFFFFFFFFull - 1024 * 1024;

	ZipWriter(Sink sink, uint16_t time, uint16_t date);

	// One stored entry. False (and the writer is failed from then on) on a bad name, a duplicate, a size limit or a sink
	// that failed.
	bool add(const std::string &name, const std::string &data);
	// The central directory and its end record. False when anything failed before or now.
	bool finish();
	bool ok() const { return ok_; }

private:
	struct Entry {
		std::string name;
		uint32_t crc = 0, size = 0, offset = 0;
	};
	bool write(const std::string &bytes);

	Sink sink_;
	uint16_t time_, date_;
	std::vector<Entry> entries_;
	uint64_t offset_ = 0;
	bool ok_ = true;
	bool finished_ = false;
};

} // namespace cf
