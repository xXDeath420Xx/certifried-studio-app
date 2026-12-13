#include "services/zip-writer.hpp"

#include <algorithm>
#include <array>

namespace cf {

namespace {

const std::array<uint32_t, 256> &crcTable()
{
	static const std::array<uint32_t, 256> table = [] {
		std::array<uint32_t, 256> t{};
		for (uint32_t i = 0; i < 256; ++i) {
			uint32_t c = i;
			for (int k = 0; k < 8; ++k) {
				c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
			}
			t[i] = c;
		}
		return t;
	}();
	return table;
}

void put16(std::string &s, uint32_t v)
{
	s += static_cast<char>(v & 0xFF);
	s += static_cast<char>((v >> 8) & 0xFF);
}

void put32(std::string &s, uint32_t v)
{
	put16(s, v & 0xFFFF);
	put16(s, (v >> 16) & 0xFFFF);
}

constexpr uint16_t kVersion = 20;           // 2.0: stored entries, folders
constexpr uint16_t kFlagUtf8 = 0x0800;      // bit 11: names are UTF-8
constexpr uint16_t kMadeByWindows = 0x0014; // 0x00 MS-DOS/FAT attributes, spec 2.0

} // namespace

uint32_t crc32(const void *data, size_t size, uint32_t crc)
{
	const auto &t = crcTable();
	const auto *p = static_cast<const unsigned char *>(data);
	crc = ~crc;
	for (size_t i = 0; i < size; ++i) {
		crc = t[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
	}
	return ~crc;
}

uint16_t dosTime(int hour, int minute, int second)
{
	hour = std::clamp(hour, 0, 23);
	minute = std::clamp(minute, 0, 59);
	second = std::clamp(second, 0, 59);
	return static_cast<uint16_t>((hour << 11) | (minute << 5) | (second / 2));
}

uint16_t dosDate(int year, int month, int day)
{
	year = std::clamp(year, 1980, 2107);
	month = std::clamp(month, 1, 12);
	day = std::clamp(day, 1, 31);
	return static_cast<uint16_t>(((year - 1980) << 9) | (month << 5) | day);
}

bool zipNameOk(const std::string &name)
{
	if (name.empty() || name.size() > 255 || name.front() == '/' || name.back() == '/') {
		return false;
	}
	for (unsigned char c : name) {
		if (c < 0x20 || c == 0x7F || c == '\\' || c == ':') {
			return false;
		}
	}
	size_t start = 0;
	while (start <= name.size()) {
		const size_t end = std::min(name.find('/', start), name.size());
		const std::string part = name.substr(start, end - start);
		if (part.empty() || part == "." || part == "..") {
			return false;
		}
		start = end + 1;
	}
	return true;
}

ZipWriter::ZipWriter(Sink sink, uint16_t time, uint16_t date) : sink_(std::move(sink)), time_(time), date_(date) {}

bool ZipWriter::write(const std::string &bytes)
{
	if (!ok_) {
		return false;
	}
	if (offset_ + bytes.size() > kMaxArchiveBytes || !sink_ || !sink_(bytes.data(), bytes.size())) {
		ok_ = false;
		return false;
	}
	offset_ += bytes.size();
	return true;
}

bool ZipWriter::add(const std::string &name, const std::string &data)
{
	if (!ok_ || finished_) {
		return false;
	}
	const bool duplicate =
		std::any_of(entries_.begin(), entries_.end(), [&](const Entry &e) { return e.name == name; });
	if (!zipNameOk(name) || duplicate || entries_.size() >= kMaxEntries || data.size() > kMaxEntryBytes ||
	    offset_ + 30 + name.size() + data.size() > kMaxArchiveBytes) {
		ok_ = false;
		return false;
	}
	Entry e;
	e.name = name;
	e.crc = crc32(data.data(), data.size());
	e.size = static_cast<uint32_t>(data.size());
	e.offset = static_cast<uint32_t>(offset_);

	std::string h;
	put32(h, 0x04034b50);
	put16(h, kVersion);
	put16(h, kFlagUtf8);
	put16(h, 0); // stored
	put16(h, time_);
	put16(h, date_);
	put32(h, e.crc);
	put32(h, e.size); // compressed = uncompressed
	put32(h, e.size);
	put16(h, static_cast<uint32_t>(name.size()));
	put16(h, 0); // no extra field
	h += name;
	if (!write(h) || !write(data)) {
		return false;
	}
	entries_.push_back(std::move(e));
	return true;
}

bool ZipWriter::finish()
{
	if (!ok_ || finished_) {
		return false;
	}
	finished_ = true;
	const uint64_t cdStart = offset_;
	for (const Entry &e : entries_) {
		std::string c;
		put32(c, 0x02014b50);
		put16(c, kMadeByWindows);
		put16(c, kVersion);
		put16(c, kFlagUtf8);
		put16(c, 0);
		put16(c, time_);
		put16(c, date_);
		put32(c, e.crc);
		put32(c, e.size);
		put32(c, e.size);
		put16(c, static_cast<uint32_t>(e.name.size()));
		put16(c, 0);    // extra
		put16(c, 0);    // comment
		put16(c, 0);    // disk
		put16(c, 0);    // internal attributes
		put32(c, 0x20); // external: FILE_ATTRIBUTE_ARCHIVE
		put32(c, e.offset);
		c += e.name;
		if (!write(c)) {
			return false;
		}
	}
	const uint64_t cdSize = offset_ - cdStart;
	std::string end;
	put32(end, 0x06054b50);
	put16(end, 0);
	put16(end, 0);
	put16(end, static_cast<uint32_t>(entries_.size()));
	put16(end, static_cast<uint32_t>(entries_.size()));
	put32(end, static_cast<uint32_t>(cdSize));
	put32(end, static_cast<uint32_t>(cdStart));
	put16(end, 0); // no comment
	return write(end);
}

} // namespace cf
