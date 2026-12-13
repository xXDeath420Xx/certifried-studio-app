#pragma once

// Optional sources (Task 3.3): the person marks a source "Optional when the PC is struggling" from its context menu in
// the Sources list or the preview; the mark is the source's private setting cf_optional=true, saved with the scene
// collection. The hide_optional_sources fix hides the visible scene items of marked sources and shows them again on
// revert. Qt UI thread only.

#include <obs.h>

#include <cstdint>
#include <string>
#include <vector>

class QMainWindow;

namespace cf::guard {

inline constexpr const char *kOptionalSetting = "cf_optional";
inline constexpr const char *kOptionalMenuText = "Optional when the PC is struggling";

bool isOptional(obs_source_t *source);
void setOptional(obs_source_t *source, bool optional);

// A scene item, by the uuid of the scene or group that holds it and its id there (both survive renames and are saved
// with the collection).
struct ItemRef {
	std::string parentUuid;
	int64_t itemId = 0;
	bool operator==(const ItemRef &o) const { return parentUuid == o.parentUuid && itemId == o.itemId; }
};

// Every visible scene item, in every scene and group of the collection, whose source is marked optional. Bounded to
// kMaxItems.
inline constexpr size_t kMaxOptionalItems = 1024;
std::vector<ItemRef> visibleOptionalItems();
// How many sources are marked optional (for the dock's explanation).
size_t optionalSourceCount();

// Hide / show the given items; returns the refs that changed (a missing or already-hidden item is skipped). show()
// only turns on items that are still hidden, so an item the person showed or removed meanwhile is left alone.
std::vector<ItemRef> hideItems(const std::vector<ItemRef> &items);
std::vector<ItemRef> showItems(const std::vector<ItemRef> &items);

// The context-menu entry: watches for OBS's source context menu (a QMenu of the main window that holds its "Remove"
// action) and adds a checkable entry for the selected sources. Install once the main window exists; remove at exit.
void installOptionalMenu(QMainWindow *main);
void removeOptionalMenu();

} // namespace cf::guard
