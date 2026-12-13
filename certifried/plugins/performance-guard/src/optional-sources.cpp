#include "optional-sources.hpp"

#include <obs-frontend-api.h>
#include <obs.hpp>

#include <QAction>
#include <QApplication>
#include <QEvent>
#include <QMainWindow>
#include <QMenu>
#include <QPointer>

namespace cf::guard {

namespace {

constexpr const char *kMenuDoneProperty = "cf_guard_optional_added";

struct EnumCtx {
	std::vector<ItemRef> *out = nullptr;
	size_t depth = 0;
};

// Visits a scene's items and, one level down, the items of its groups (OBS groups do not nest).
bool collectVisibleOptional(obs_scene_t *scene, obs_sceneitem_t *item, void *param)
{
	auto *ctx = static_cast<EnumCtx *>(param);
	if (ctx->out->size() >= kMaxOptionalItems) {
		return false;
	}
	obs_source_t *source = obs_sceneitem_get_source(item);
	if (source && isOptional(source) && obs_sceneitem_visible(item)) {
		const char *uuid = obs_source_get_uuid(obs_scene_get_source(scene));
		if (uuid && *uuid) {
			ctx->out->push_back({uuid, obs_sceneitem_get_id(item)});
		}
	}
	if (obs_sceneitem_is_group(item) && ctx->depth == 0) {
		ctx->depth++;
		obs_sceneitem_group_enum_items(item, collectVisibleOptional, ctx);
		ctx->depth--;
	}
	return true;
}

// The item a ref names, or null. The returned item is only valid while `holder` holds its scene's source.
obs_sceneitem_t *findItem(const ItemRef &ref, OBSSourceAutoRelease &holder)
{
	if (ref.parentUuid.empty() || ref.parentUuid.size() > 64) {
		return nullptr;
	}
	holder = obs_get_source_by_uuid(ref.parentUuid.c_str());
	if (!holder) {
		return nullptr;
	}
	obs_scene_t *scene = obs_group_or_scene_from_source(holder);
	if (!scene) {
		return nullptr;
	}
	return obs_scene_find_sceneitem_by_id(scene, ref.itemId);
}

struct SelectedCtx {
	std::vector<OBSWeakSource> *out;
	size_t depth = 0;
};

bool collectSelected(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	auto *ctx = static_cast<SelectedCtx *>(param);
	if (ctx->out->size() >= 256) {
		return false;
	}
	if (obs_sceneitem_selected(item)) {
		OBSWeakSourceAutoRelease weak = obs_source_get_weak_source(obs_sceneitem_get_source(item));
		ctx->out->emplace_back(weak.Get());
	}
	if (obs_sceneitem_is_group(item) && ctx->depth == 0) {
		ctx->depth++;
		obs_sceneitem_group_enum_items(item, collectSelected, ctx);
		ctx->depth--;
	}
	return true;
}

// The selected items' sources in the scene the Sources list shows (the preview scene in Studio Mode).
std::vector<OBSWeakSource> selectedSources()
{
	std::vector<OBSWeakSource> out;
	OBSSourceAutoRelease sceneSource = obs_frontend_preview_program_mode_active()
						   ? obs_frontend_get_current_preview_scene()
						   : obs_frontend_get_current_scene();
	obs_scene_t *scene = obs_scene_from_source(sceneSource);
	if (!scene) {
		return out;
	}
	SelectedCtx ctx{&out};
	obs_scene_enum_items(scene, collectSelected, &ctx);
	return out;
}

class OptionalMenuFilter : public QObject {
public:
	explicit OptionalMenuFilter(QMainWindow *main) : QObject(main), main_(main) {}

protected:
	bool eventFilter(QObject *obj, QEvent *event) override
	{
		// Polish comes before the menu computes its size; Show is the fallback if it was polished earlier.
		if (event->type() != QEvent::Polish && event->type() != QEvent::Show) {
			return false;
		}
		try {
			auto *menu = qobject_cast<QMenu *>(obj);
			if (!menu || !main_ || menu->parentWidget() != main_ ||
			    menu->property(kMenuDoneProperty).toBool()) {
				return false;
			}
			if (!remove_) {
				remove_ = main_->findChild<QAction *>(QStringLiteral("actionRemoveSource"));
			}
			if (!remove_ || !menu->actions().contains(remove_.data())) {
				return false;
			}
			menu->setProperty(kMenuDoneProperty, true);
			addEntry(menu);
		} catch (...) {
			blog(LOG_WARNING, "[performance-guard] could not add the optional-source menu entry");
		}
		return false;
	}

private:
	static void addEntry(QMenu *menu)
	{
		std::vector<OBSWeakSource> selected = selectedSources();
		if (selected.empty()) {
			return;
		}
		bool allOptional = true;
		for (const OBSWeakSource &weak : selected) {
			OBSSourceAutoRelease s = obs_weak_source_get_source(weak);
			if (s && !isOptional(s)) {
				allOptional = false;
			}
		}
		menu->addSeparator();
		QAction *action = menu->addAction(QString::fromUtf8(kOptionalMenuText));
		action->setCheckable(true);
		action->setChecked(allOptional);
		action->setToolTip(QStringLiteral(
			"The performance guard's \"Hide optional sources\" fix hides these when the PC cannot keep up."));
		QObject::connect(action, &QAction::triggered, action, [selected, allOptional]() {
			try {
				for (const OBSWeakSource &weak : selected) {
					OBSSourceAutoRelease s = obs_weak_source_get_source(weak);
					if (s) {
						setOptional(s, !allOptional);
					}
				}
			} catch (...) {
				blog(LOG_WARNING, "[performance-guard] could not change the optional mark");
			}
		});
	}

	QPointer<QMainWindow> main_;
	QPointer<QAction> remove_;
};

QPointer<OptionalMenuFilter> g_filter;

} // namespace

bool isOptional(obs_source_t *source)
{
	if (!source) {
		return false;
	}
	OBSDataAutoRelease priv = obs_source_get_private_settings(source);
	return priv && obs_data_get_bool(priv, kOptionalSetting);
}

void setOptional(obs_source_t *source, bool optional)
{
	if (!source) {
		return;
	}
	OBSDataAutoRelease priv = obs_source_get_private_settings(source);
	if (!priv) {
		return;
	}
	if (optional) {
		obs_data_set_bool(priv, kOptionalSetting, true);
	} else {
		obs_data_erase(priv, kOptionalSetting);
	}
	blog(LOG_INFO, "[performance-guard] a source was %s as optional", optional ? "marked" : "unmarked");
}

std::vector<ItemRef> visibleOptionalItems()
{
	std::vector<ItemRef> out;
	obs_frontend_source_list scenes = {};
	obs_frontend_get_scenes(&scenes);
	for (size_t i = 0; i < scenes.sources.num && out.size() < kMaxOptionalItems; ++i) {
		obs_scene_t *scene = obs_scene_from_source(scenes.sources.array[i]);
		if (!scene) {
			continue;
		}
		EnumCtx ctx{&out};
		obs_scene_enum_items(scene, collectVisibleOptional, &ctx);
	}
	obs_frontend_source_list_free(&scenes);
	return out;
}

size_t optionalSourceCount()
{
	size_t n = 0;
	obs_enum_sources(
		[](void *param, obs_source_t *source) {
			if (isOptional(source)) {
				++*static_cast<size_t *>(param);
			}
			return true;
		},
		&n);
	// Groups are not in obs_enum_sources; count marked groups through the scenes.
	obs_frontend_source_list scenes = {};
	obs_frontend_get_scenes(&scenes);
	for (size_t i = 0; i < scenes.sources.num; ++i) {
		obs_scene_t *scene = obs_scene_from_source(scenes.sources.array[i]);
		if (!scene) {
			continue;
		}
		obs_scene_enum_items(
			scene,
			[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
				if (obs_sceneitem_is_group(item) && isOptional(obs_sceneitem_get_source(item))) {
					++*static_cast<size_t *>(param);
				}
				return true;
			},
			&n);
	}
	obs_frontend_source_list_free(&scenes);
	return n;
}

std::vector<ItemRef> hideItems(const std::vector<ItemRef> &items)
{
	std::vector<ItemRef> changed;
	for (const ItemRef &ref : items) {
		OBSSourceAutoRelease holder;
		obs_sceneitem_t *item = findItem(ref, holder);
		if (item && obs_sceneitem_visible(item)) {
			obs_sceneitem_set_visible(item, false);
			changed.push_back(ref);
		}
	}
	return changed;
}

std::vector<ItemRef> showItems(const std::vector<ItemRef> &items)
{
	std::vector<ItemRef> changed;
	for (const ItemRef &ref : items) {
		OBSSourceAutoRelease holder;
		obs_sceneitem_t *item = findItem(ref, holder);
		if (item && !obs_sceneitem_visible(item)) {
			obs_sceneitem_set_visible(item, true);
			changed.push_back(ref);
		}
	}
	return changed;
}

void installOptionalMenu(QMainWindow *main)
{
	if (!main || g_filter) {
		return;
	}
	g_filter = new OptionalMenuFilter(main);
	qApp->installEventFilter(g_filter);
}

void removeOptionalMenu()
{
	if (g_filter) {
		qApp->removeEventFilter(g_filter);
		delete g_filter.data();
	}
}

} // namespace cf::guard
