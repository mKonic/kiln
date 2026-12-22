// The screens of MediaScreen.h in kiln++.
#include <kiln/kiln_playback.hpp>
#include <kiln/kilnpp_paging.hpp>

#include <memory>
#include <string>
#include <vector>

namespace playback = kpp::playback;
namespace paging = kpp::paging;

namespace {
    void label(const std::string& s, const char* tag) { kpp::text(s, tag).test_tag(tag); }
    void button(const char* tag, std::function<void()> click) { kpp::text(tag, tag).test_tag(tag).on_click(std::move(click)); }

    void player_screen() {
        kpp::Player player;
        kpp::MediaSession session(player);
        const auto heard = kpp::remember_state(std::string());
        const auto started = kpp::remember_state(false);
        if (!started.get()) {
            started.set(true);
            playback::set_items(player, {
                playback::Item().uri("https://a.test/a").id("a").metadata(playback::MediaMetadata().title("First")),
                playback::Item().uri("https://a.test/b").id("b").metadata(playback::MediaMetadata().title("Second").artist("Us").track_number(2))
                    .clip(playback::MediaItemClippingConfiguration().start_position_ms(1000).end_position_ms(9000))
                    .license(playback::License().scheme("clearkey").url("https://keys.test").headers({ playback::Header().name("X-Test").value("yes") }).multi_session(true)),
            }, 1, 500);
            playback::set_playlist_details(player, playback::MediaMetadata().title("a mix"));
            playback::set_seek_steps(player, playback::SeekSteps().back_ms(7000));
            playback::set_attributes(player, playback::AudioAttributes().content_type(KILN_AUDIO_CONTENT_TYPE_MOVIE), false);
            player.setVolume(0.5f);
            player.prepare();
            playback::set_session_details(session, playback::MediaMetadata().title("On the radio"));
            playback::set_session_activity(session, "app://now");
            playback::answer_requests(session, [](playback::ItemsWanted wanted) {
                const std::string id = wanted.at(0).id();
                if (id == "nothing") return;
                for (int i = 0; i < 3; ++i)
                    wanted.add(playback::Item().uri("https://a.test/" + id + "/" + std::to_string(i)).id(id + "/" + std::to_string(i)).metadata(playback::MediaMetadata().title(i ? "More" : "One")));
            });
        }
        const auto hear = [=](const std::string& s) { heard.set(heard.get() + s + ", "); };
        const auto why = [](bool seek) { return seek ? " (seek)" : " (other)"; };
        playback::while_playing(player, playback::Events()
            .on_item([=](int32_t i, kiln_media_item_transition_reason r) { if (r == KILN_MEDIA_ITEM_TRANSITION_REASON_SEEK) hear("item " + std::to_string(i) + why(true)); })
            .on_jump([=](int32_t from, int64_t, int32_t to, int64_t, kiln_discontinuity_reason r) {
                if (r == KILN_DISCONTINUITY_REASON_SEEK) hear(std::to_string(from) + " to " + std::to_string(to) + why(true));
            })
            .on_first_frame([=] { hear("picture"); })
            .on_error([=](int32_t code, const char* message) { hear(std::to_string(code) + " " + message); }));
        kpp::column().content([=] {
            const std::string mix = playback::playlist_details(player).title();
            if (const auto item = playback::current_item(player)) {
                const auto about = item.about();
                const auto track = about.track_number();
                label(item.id() + " " + about.title() + " by " + about.artist() + ", track " + (track ? std::to_string(*track) : "none") + ", " + std::to_string(player.state().current_media_item_index + 1) +
                      " of " + std::to_string(playback::item_count(player)) + ", next " + std::to_string(playback::next_index(player)) + ", previous " + std::to_string(playback::previous_index(player)) + ", " + mix, "item");
            } else {
                label("nothing, " + mix, "item");
            }
            const auto steps = playback::seek_steps_of(player);
            label("back " + std::to_string(steps.back_ms) + ", forward " + std::to_string(steps.forward_ms), "steps");
            const auto tracks = playback::tracks_of(player);
            std::string s;
            for (int g = 0; g < tracks.count(); ++g) {
                s += tracks.id(g) + ":";
                for (int t = 0; t < tracks.track_count(g); ++t) {
                    const auto format = tracks.format(g, t);
                    s += std::string(t ? ", " : " ") + format.language() + " " + std::to_string(format.numbers().bitrate) + (tracks.is_track_selected(g, t) ? " on" : " off");
                }
            }
            label(s, "tracks");
            label(std::string(playback::can(player, KILN_PLAYER_COMMAND_SEEK_TO_MEDIA_ITEM) ? "can" : "cannot") + " seek, " +
                  (playback::can(player, KILN_PLAYER_COMMAND_SET_DEVICE_VOLUME) ? "can" : "cannot") + " set the device's volume", "can");
            label(heard.get(), "heard");
            const auto status = playback::status_of(player);
            label(status.error_code ? std::to_string(status.error_code) + " " + playback::error_name(status.error_code) + " at " + std::to_string(status.error_time_ms)
                  : status.is_live ? "live, " + std::to_string(playback::live_settings_of(player).target_offset_ms) + " ms behind" : "fine", "status");
            button("select", [=] {
                playback::set_track_selection(player, playback::TrackSelectionParameters().max_video_height(720).preferred_audio_languages({ "ja", "en" }).disabled_track_types({ KILN_TRACK_TYPE_TEXT })
                    .overrides({ playback::TrackSelectionOverride().type(KILN_TRACK_TYPE_AUDIO).group_id("m1").track_indices({ 1 }) }));
            });
            button("select more", [=] {
                auto now = playback::track_selection_of(player);
                now.max_video_height = 480;
                playback::set_track_selection(player, now);
            });
            button("previous", [=] { playback::seek_to_previous_item(player); });
            button("mute", [=] { playback::mute(player); });
            button("unmute", [=] { playback::unmute(player); });
            button("window", [=] { playback::set_video_window(player, reinterpret_cast<void*>(0x40)); });
            button("clear", [=] { playback::clear_items(player); });
            playback::subtitles(player).test_tag("subtitles").size(100, 40).bottom_padding_fraction(0.1f);
            const auto words = kpp::TextBuilder().text("Hello").build();
            playback::cue_subtitles().test_tag("own subtitles").size(100, 40).cues({ playback::Cue().text(words).line(0.5f) });
        });
    }

    std::string size_of(const kiln_image_bitmap* b) { return std::to_string(kiln_image_bitmap_width(b)) + " x " + std::to_string(kiln_image_bitmap_height(b)); }

    void pictures() {
        const auto states = kpp::remember_state(std::string());
        const auto got = kpp::remember_state(std::string());
        const auto caches = kpp::remember_state(std::string());
        const auto key = kpp::remember_state(std::string());
        const auto blue = [] {
            return kpp::ImageLoad().model("data:image/x-test;base64,Z29vZA==").width(2).height(2).memory_key("blue").change_key("blue").change([](const kiln_image_bitmap*, int32_t w, int32_t h) {
                const std::vector<uint32_t> pixels(size_t(w) * size_t(h), 0xff0000ff);
                return kpp::images::from_pixels(w, h, pixels.data());
            });
        };
        const auto look = [=] {
            caches.set(kpp::current_image_cache_sizes().memory_bytes ? "something" : "nothing");
        };
        const auto show = [](const char* model, const char* tag) {
            kpp::picture_content().load(kpp::ImageLoad().model(model)).size(40).content([=](kpp::LoadedImageScope scope) {
                const auto image = scope.image();
                switch (image.state()) {
                    case KILN_IMAGE_LOAD_STATE_SUCCESS: kpp::picture_of(scope).test_tag("picture"); label("loaded " + size_of(image.picture()), tag); break;
                    case KILN_IMAGE_LOAD_STATE_FAILED: label("failed", tag); break;
                    default: label("loading", tag);
                }
            });
        };
        kpp::column().content([=] {
            show("data:image/x-test;base64,Z29vZA==", "good");
            show("data:image/x-test;base64,YmFk", "bad");
            kpp::loaded_picture().load(kpp::ImageLoad().model("data:image/x-test;base64,Z29vZA==").memory(KILN_IMAGE_CACHING_OFF)).content_description("Plain").test_tag("plain").size(40)
                .on_state([=](kpp::LoadedImage i) {
                    states.set(states.get() + (i.state() == KILN_IMAGE_LOAD_STATE_LOADING ? "loading, " : i.state() == KILN_IMAGE_LOAD_STATE_SUCCESS ? "success, " : "failed, "));
                });
            label(states.get(), "states");
            button("load", [=] {
                kpp::load_picture(blue(), [=](kpp::LoadedImage i) {
                    key.set(i.memory_key());
                    look();
                    got.set(size_of(i.picture()) + " blue, " + (kpp::picture_in_memory(blue()) ? "in the memory" : "gone"));
                });
            });
            button("forget", [=] { if (kpp::forget_image(key.get()) && !kpp::picture_in_memory(blue())) got.set("forgotten"); });
            button("clear", [=] { kpp::clear_image_memory(); look(); });
            label(got.get(), "got");
            label(caches.get(), "caches");
        });
    }

    void surfaces() {
        const auto said = kpp::remember_state(std::string());
        const auto say = [=](const std::string& s) { said.set(said.get() + s + ", "); };
        kpp::column().content([=] {
            kpp::external_surface().size(100, 50).buffer_size({ 64, 32 }).is_opaque(false).is_secure(true).z_order(KILN_ANDROID_EXTERNAL_SURFACE_Z_ORDER_ON_TOP)
                .on_created([=](void* window, int32_t w, int32_t h) { if (window) say("made " + std::to_string(w) + " x " + std::to_string(h)); })
                .on_changed([=](void*, int32_t w, int32_t h) { say("now " + std::to_string(w) + " x " + std::to_string(h)); })
                .on_destroyed([=](void*) { say("gone"); });
            kpp::embedded_external_surface().size(100, 50).transform({ 1, 0, 5, 0, 1, 0, 0, 0, 1 });
            label(said.get(), "surface");
        });
    }

    void stored() {
        using Store = std::vector<int>;
        const auto asked = kpp::remember_state(std::string());
        const auto store = kpp::remember_state(std::make_shared<Store>());
        const auto all = store.get();
        const auto list = paging::remember_remote_list<int>(paging::Config().page_size(2).initial_load_size(2), [=](paging::Page<int> page) {
            size_t from = page.key() ? std::stoul(*page.key()) : 0;
            if (from >= all->size()) from = all->empty() ? 0 : (all->size() - 1) / 2 * 2;      // it got shorter
            Store items;
            for (size_t i = from; i < all->size() && i < from + 2; ++i) items.push_back((*all)[i]);
            page.finish(items, from ? std::optional(std::to_string(from - 2)) : std::nullopt, from + 2 < all->size() ? std::optional(std::to_string(from + 2)) : std::nullopt);
        }, [=](paging::Remote<int> remote) {
            if (remote.type() == KILN_LOAD_TYPE_PREPEND) return remote.finish(true);
            if (remote.type() == KILN_LOAD_TYPE_REFRESH) {
                asked.set(asked.get() + "start over; ");
                *all = { 0, 1 };
                return remote.finish(false);
            }
            asked.set(asked.get() + "after " + (remote.last() ? std::to_string(*remote.last()) : "nothing") + "; ");
            all->insert(all->end(), { 2, 3 });
            remote.finish(true);
        });
        std::string s;
        for (int i = 0; i < list.count(); ++i)
            if (const auto n = list.get(i)) s += (i ? " " : "") + std::to_string(*n);
        kpp::column().content([=] {
            label(s + (list.status(KILN_LOAD_TYPE_APPEND) == KILN_PAGING_STATUS_ENDED ? ", ended" : ", more"), "list");
            label(asked.get(), "asked");
            button("store", [=] { all->push_back(9); list.reload(); });
            button("refresh", [=] { list.refresh(); });
        });
    }
}

void kpp_media_screens(int part) {
    switch (part) {
        case 0: return player_screen();
        case 1: return pictures();
        case 2: return surfaces();
        case 3: return stored();
    }
}
