#pragma once

#include "common/content/world_content_service.h"
#include "common/server_event_scheduler.h"
#include "common/strings.h"

#include <algorithm>
class Zone;

class ZoneEventScheduler : public ServerEventScheduler {
public:
	void Process(Zone *zone, WorldContentService *content_service);
	void ReapplyActiveRules();
	void SyncEventDataWithActiveEvents();

	bool HotzoneOnBoot(const std::string &short_name, bool hotzone)
	{
		ForEachActiveOnBoot(ServerEvents::EVENT_TYPE_HOT_ZONE_ACTIVE, [&](const auto &event) {
			if (!short_name.empty() && Strings::SearchDelim(event.event_data, short_name) != std::string::npos) {
				hotzone = true;
			}
		});
		return hotzone;
	}

	static ZoneEventScheduler* Instance()
	{
		static ZoneEventScheduler instance;
		return &instance;
	}

protected:
	// Active IDs survive worker reuse. Consult the current schedule so a
	// deletion or an edit received while idle supersedes the cached event.
	template<typename Apply>
	void ForEachActiveOnBoot(const std::string &type, Apply apply)
	{
		std::erase_if(m_active_events, [&](const auto &active) {
			if (active.event_type != type) {
				return false;
			}
			auto current = std::find_if(m_events.begin(), m_events.end(), [&](const auto &event) {
				return event.id == active.id && event.event_type == active.event_type;
			});
			if (current == m_events.end() || !ValidateEventReadyToActivate(*current)) {
				return true;
			}
			apply(*current);
			return false;
		});
	}
};
