#include "pdh-gpu.hpp"

#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>

#include <string>
#include <utility>
#include <vector>

namespace cf::guard {

struct PdhGpu::Impl {
	PDH_HQUERY query = nullptr;
	PDH_HCOUNTER counter = nullptr;
	bool primed = false;
	std::vector<BYTE> buffer;
};

PdhGpu::PdhGpu()
{
	try {
		impl_ = std::make_unique<Impl>();
		if (PdhOpenQueryW(nullptr, 0, &impl_->query) != ERROR_SUCCESS) {
			impl_->query = nullptr;
			return;
		}
		if (PdhAddEnglishCounterW(impl_->query, L"\\GPU Engine(*)\\Utilization Percentage", 0,
					  &impl_->counter) != ERROR_SUCCESS) {
			PdhCloseQuery(impl_->query);
			impl_->query = nullptr;
			impl_->counter = nullptr;
		}
	} catch (...) {
	}
}

PdhGpu::~PdhGpu()
{
	if (impl_ && impl_->query) {
		PdhCloseQuery(impl_->query);
	}
}

bool PdhGpu::available() const
{
	return impl_ && impl_->query && impl_->counter;
}

std::optional<double> PdhGpu::utilization(const AdapterLuid &adapter)
{
	try {
		if (!available()) {
			return std::nullopt;
		}
		if (PdhCollectQueryData(impl_->query) != ERROR_SUCCESS) {
			return std::nullopt;
		}
		if (!impl_->primed) {
			impl_->primed = true; // a rate needs two collections
			return std::nullopt;
		}

		// Instances come and go between the size query and the read; try a few times, never past the cap.
		for (int attempt = 0; attempt < 3; ++attempt) {
			DWORD bytes = 0, count = 0;
			PDH_STATUS st = PdhGetFormattedCounterArrayW(impl_->counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100,
								     &bytes, &count, nullptr);
			if (st != PDH_MORE_DATA) {
				return std::nullopt; // no instances (no GPU driver counters) or an error
			}
			if (bytes == 0 || bytes > kMaxBufferBytes) {
				return std::nullopt;
			}
			impl_->buffer.assign(static_cast<size_t>(bytes) + 1024, 0); // a little room for new instances
			bytes = static_cast<DWORD>(impl_->buffer.size());
			auto *items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W *>(impl_->buffer.data());
			st = PdhGetFormattedCounterArrayW(impl_->counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes,
							  &count, items);
			if (st == PDH_MORE_DATA) {
				continue;
			}
			if (st != ERROR_SUCCESS) {
				return std::nullopt;
			}

			std::vector<std::pair<std::wstring, double>> values;
			values.reserve(count);
			for (DWORD i = 0; i < count; ++i) {
				const PDH_FMT_COUNTERVALUE &v = items[i].FmtValue;
				if (v.CStatus != PDH_CSTATUS_VALID_DATA && v.CStatus != PDH_CSTATUS_NEW_DATA) {
					continue;
				}
				if (!items[i].szName) {
					continue;
				}
				// Names point into the same buffer; parseGpuEngineInstance caps their length.
				const wchar_t *name = items[i].szName;
				size_t n = 0;
				while (n < 512 && name[n] != L'\0') {
					++n;
				}
				values.emplace_back(std::wstring(name, n), v.doubleValue);
			}
			return gpuUtilization(values, adapter);
		}
		return std::nullopt;
	} catch (...) {
		return std::nullopt;
	}
}

} // namespace cf::guard
