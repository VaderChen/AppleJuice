        else if (symbol == "DwmRegisterThumbnail" || symbol == "DwmUpdateThumbnailProperties" ||
                 symbol == "DwmUnregisterThumbnail" || symbol == "DwmQueryThumbnailSourceSize") {
#include "windows_dwm_thumbnail_render.inc"
            constexpr std::uint32_t invalid = 0x80070057U;
            result = [&]() -> std::uint32_t {
              try {
                if (symbol == "DwmRegisterThumbnail") {
                    if (!arg(2) || !arg(0) || !arg(1)) return invalid;
                    const auto destination = dwm_window(arg(0)), source = dwm_window(arg(1));
                    if (!destination || !source || destination->process != process_id() ||
                        destination->parent || source->parent || ((destination->style | source->style) & 0x40000000U)) return invalid;
                    memory.check(GuestAddress{arg(2)}, x86_ ? 4 : 8, Access::Write);
                    auto& thumbnails = *dwm_thumbnails(processes_, true);
                    const auto id = gui_.next_object++;
                    thumbnails.entries.emplace(id, DwmThumbnail{arg(0), arg(1), {}, {}});
                    memory.store(GuestAddress{arg(2)}, x86_ ? 32 : 64, id);
                    return 0;
                }
                auto* thumbnails = dwm_thumbnails(processes_);
                if (!thumbnails) return invalid;
                const auto it = thumbnails->entries.find(arg(0));
                if (it == thumbnails->entries.end()) return invalid;
                if (symbol == "DwmUnregisterThumbnail") {
                    if (auto* presenter = dynamic_cast<DwmThumbnailPresenter*>(native_gui_.get())) presenter->hide_thumbnail(it->first);
                    thumbnails->entries.erase(it);
                    return 0;
                }
                const auto source = dwm_window(it->second.source);
                if (!source || !arg(1)) return invalid;
                if (symbol == "DwmQueryThumbnailSourceSize") {
                    memory.check(GuestAddress{arg(1)}, 8, Access::Write);
                    memory.store(GuestAddress{arg(1)}, 32, source->outer_width);
                    memory.store(GuestAddress{arg(1) + 4}, 32, source->outer_height);
                    return 0;
                }
                const auto address = arg(1);
                const auto flags = memory.load(GuestAddress{address}, 32);
                if (flags & ~31U) return invalid;
                const auto rect = [&](unsigned offset) {
                    GuiRect value{};
                    for (unsigned i = 0; i < 4; ++i)
                        value[i] = static_cast<std::int32_t>(memory.load(GuestAddress{address + offset + i * 4}, 32));
                    return value;
                };
                auto next = it->second;
                if (flags & 1U) next.destination_rect = rect(4);
                if (flags & 2U) next.source_rect = rect(20);
                if (flags & 4U) next.opacity = static_cast<unsigned char>(memory.load(GuestAddress{address + 36}, 8));
                if (flags & 8U) next.visible = memory.load(GuestAddress{address + 37}, 32) != 0;
                if (flags & 16U) next.client_only = memory.load(GuestAddress{address + 41}, 32) != 0;
                it->second = next;
                dwm_refresh(*thumbnails, true);
                return 0;
            } catch (const MemoryFault&) { return invalid; }
              catch (const std::bad_alloc&) { return 0x8007000eU; }
            }();
        }
