// Audio Share - native Linux/ARM GUI client.
//
// A GTK4 + libadwaita port of the Android app's UI:
//   Home     - host/port fields, big play/pause button, status card
//   Audio    - volume, buffer latency, mute
//   Settings - ALSA device, reconnect options, auto start, about

#include <adwaita.h>
#include <gtk/gtk.h>

#include <cmath>
#include <cstdlib>
#include <string>

#include "client_controller.hpp"

namespace {

constexpr const char* kAppVersion = "0.2.0";

struct App {
    ClientController* controller = nullptr;
    GtkWidget* window = nullptr;

    GtkWidget* host_entry = nullptr;
    GtkWidget* port_entry = nullptr;
    GtkWidget* play_button = nullptr;
    GtkWidget* play_image = nullptr;
    GtkWidget* message_view = nullptr;

    GtkWidget* volume_row = nullptr;
    GtkWidget* volume_scale = nullptr;
    GtkWidget* mute_row = nullptr;
    GtkWidget* latency_row = nullptr;
    GtkWidget* latency_scale = nullptr;

    GtkWidget* device_row = nullptr;
    GtkWidget* reconnect_switch = nullptr;
    GtkWidget* retry_row = nullptr;
    GtkWidget* autostart_switch = nullptr;

    int latency_ms = 200;
    bool last_active = false;
    std::string last_status;
    guint tick_source = 0;
    guint save_source = 0;
};

// ---------------------------------------------------------------- config

std::string config_path()
{
    return std::string(g_get_user_config_dir()) + "/audio-share-client/config.ini";
}

std::string key_string(GKeyFile* kf, const char* key, const char* fallback)
{
    char* value = g_key_file_get_string(kf, "client", key, nullptr);
    std::string result = value ? value : fallback;
    g_free(value);
    return result;
}

int key_int(GKeyFile* kf, const char* key, int fallback)
{
    GError* error = nullptr;
    int value = g_key_file_get_integer(kf, "client", key, &error);
    if (error) {
        g_error_free(error);
        return fallback;
    }
    return value;
}

bool key_bool(GKeyFile* kf, const char* key, bool fallback)
{
    GError* error = nullptr;
    gboolean value = g_key_file_get_boolean(kf, "client", key, &error);
    if (error) {
        g_error_free(error);
        return fallback;
    }
    return value != FALSE;
}

double key_double(GKeyFile* kf, const char* key, double fallback)
{
    GError* error = nullptr;
    double value = g_key_file_get_double(kf, "client", key, &error);
    if (error) {
        g_error_free(error);
        return fallback;
    }
    return value;
}

void load_config(App* app)
{
    GKeyFile* kf = g_key_file_new();
    if (g_key_file_load_from_file(kf, config_path().c_str(), G_KEY_FILE_NONE, nullptr)) {
        const std::string host = key_string(kf, "host", "");
        const int port = key_int(kf, "port", 65530);
        const std::string device = key_string(kf, "device", "default");
        const double volume = key_double(kf, "volume", 1.0);
        const bool muted = key_bool(kf, "muted", false);
        const bool reconnect = key_bool(kf, "auto_reconnect", true);
        const int retry_delay = key_int(kf, "retry_delay", 2);
        const bool autostart = key_bool(kf, "auto_start", false);
        const int latency = key_int(kf, "latency_ms", 200);

        gtk_editable_set_text(GTK_EDITABLE(app->host_entry), host.c_str());
        gtk_editable_set_text(GTK_EDITABLE(app->port_entry), std::to_string(port).c_str());
        gtk_editable_set_text(GTK_EDITABLE(app->device_row), device.empty() ? "default" : device.c_str());
        gtk_range_set_value(GTK_RANGE(app->volume_scale), volume);
        adw_switch_row_set_active(ADW_SWITCH_ROW(app->mute_row), muted);
        adw_switch_row_set_active(ADW_SWITCH_ROW(app->reconnect_switch), reconnect);
        adw_spin_row_set_value(ADW_SPIN_ROW(app->retry_row), retry_delay);
        adw_switch_row_set_active(ADW_SWITCH_ROW(app->autostart_switch), autostart);
        gtk_range_set_value(GTK_RANGE(app->latency_scale), latency);
    }
    g_key_file_free(kf);
}

void save_config(App* app)
{
    GKeyFile* kf = g_key_file_new();

    g_key_file_set_string(kf, "client", "host", gtk_editable_get_text(GTK_EDITABLE(app->host_entry)));
    const int port = std::atoi(gtk_editable_get_text(GTK_EDITABLE(app->port_entry)));
    g_key_file_set_integer(kf, "client", "port", (port >= 1 && port <= 65535) ? port : 65530);
    const char* device = gtk_editable_get_text(GTK_EDITABLE(app->device_row));
    g_key_file_set_string(kf, "client", "device", (device && *device) ? device : "default");
    g_key_file_set_double(kf, "client", "volume", gtk_range_get_value(GTK_RANGE(app->volume_scale)));
    g_key_file_set_boolean(kf, "client", "muted", adw_switch_row_get_active(ADW_SWITCH_ROW(app->mute_row)));
    g_key_file_set_boolean(kf, "client", "auto_reconnect", adw_switch_row_get_active(ADW_SWITCH_ROW(app->reconnect_switch)));
    g_key_file_set_integer(kf, "client", "retry_delay", int(adw_spin_row_get_value(ADW_SPIN_ROW(app->retry_row))));
    g_key_file_set_boolean(kf, "client", "auto_start", adw_switch_row_get_active(ADW_SWITCH_ROW(app->autostart_switch)));
    g_key_file_set_integer(kf, "client", "latency_ms", app->latency_ms);

    gsize length = 0;
    char* data = g_key_file_to_data(kf, &length, nullptr);
    if (data) {
        const std::string directory = std::string(g_get_user_config_dir()) + "/audio-share-client";
        g_mkdir_with_parents(directory.c_str(), 0700);
        g_file_set_contents(config_path().c_str(), data, gssize(length), nullptr);
        g_free(data);
    }
    g_key_file_free(kf);
}

gboolean on_save_tick(gpointer data)
{
    App* app = static_cast<App*>(data);
    app->save_source = 0;
    save_config(app);
    return G_SOURCE_REMOVE;
}

// Debounced save: settings survive the app being killed or backgrounded,
// not just a clean window close.
void schedule_save(App* app)
{
    if (app->save_source) {
        g_source_remove(app->save_source);
    }
    app->save_source = g_timeout_add(400, on_save_tick, app);
}

// ---------------------------------------------------------------- helpers

void set_error_class(GtkWidget* widget, bool error)
{
    if (error) {
        gtk_widget_add_css_class(widget, "error");
    } else {
        gtk_widget_remove_css_class(widget, "error");
    }
}

void apply_volume(App* app)
{
    const double linear = gtk_range_get_value(GTK_RANGE(app->volume_scale));
    const bool muted = adw_switch_row_get_active(ADW_SWITCH_ROW(app->mute_row));
    const float db = linear > 0.0001 ? float(20.0 * std::log10(linear)) : -60.0f;

    app->controller->set_gain_db(db);
    app->controller->set_muted(muted || linear <= 0.0);

    char* subtitle = g_strdup_printf("%.2f%s", linear, muted ? " (muted)" : "");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(app->volume_row), subtitle);
    g_free(subtitle);
}

void apply_latency(App* app)
{
    app->latency_ms = int(gtk_range_get_value(GTK_RANGE(app->latency_scale)));
    char* subtitle = g_strdup_printf("%d ms", app->latency_ms);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(app->latency_row), subtitle);
    g_free(subtitle);
}

void start_playback(App* app)
{
    const char* host = gtk_editable_get_text(GTK_EDITABLE(app->host_entry));
    const char* port_text = gtk_editable_get_text(GTK_EDITABLE(app->port_entry));
    const int port = std::atoi(port_text);

    const bool host_ok = host && *host;
    const bool port_ok = port >= 1 && port <= 65535;
    set_error_class(app->host_entry, !host_ok);
    set_error_class(app->port_entry, !port_ok);
    if (!host_ok || !port_ok) {
        return;
    }

    const char* device = gtk_editable_get_text(GTK_EDITABLE(app->device_row));
    app->controller->start(host, port, (device && *device) ? device : "default", app->latency_ms);
}

// ---------------------------------------------------------------- callbacks

void on_play_clicked(GtkButton*, gpointer data)
{
    App* app = static_cast<App*>(data);
    if (app->controller->active()) {
        app->controller->stop();
    } else {
        start_playback(app);
    }
}

void on_volume_changed(GtkRange*, gpointer data)
{
    App* app = static_cast<App*>(data);
    apply_volume(app);
    schedule_save(app);
}

void on_mute_changed(GObject*, GParamSpec*, gpointer data)
{
    App* app = static_cast<App*>(data);
    apply_volume(app);
    schedule_save(app);
}

void on_latency_changed(GtkRange*, gpointer data)
{
    App* app = static_cast<App*>(data);
    apply_latency(app);
    schedule_save(app);
}

void on_reconnect_changed(GObject* object, GParamSpec*, gpointer data)
{
    App* app = static_cast<App*>(data);
    app->controller->set_auto_reconnect(adw_switch_row_get_active(ADW_SWITCH_ROW(object)));
    schedule_save(app);
}

void on_retry_changed(GObject* object, GParamSpec*, gpointer data)
{
    App* app = static_cast<App*>(data);
    app->controller->set_retry_delay(int(adw_spin_row_get_value(ADW_SPIN_ROW(object))));
    schedule_save(app);
}

void on_entry_changed(GtkEditable*, gpointer data)
{
    schedule_save(static_cast<App*>(data));
}

void on_setting_changed(GObject*, GParamSpec*, gpointer data)
{
    schedule_save(static_cast<App*>(data));
}

gboolean on_tick(gpointer data)
{
    App* app = static_cast<App*>(data);

    const bool active = app->controller->active();
    if (active != app->last_active) {
        app->last_active = active;
        g_object_set(app->play_image, "icon-name",
                     active ? "media-playback-pause-symbolic" : "media-playback-start-symbolic", nullptr);
        gtk_widget_set_sensitive(app->host_entry, !active);
        gtk_widget_set_sensitive(app->port_entry, !active);
    }

    const std::string status = app->controller->status();
    if (status != app->last_status) {
        app->last_status = status;
        GtkTextBuffer* buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app->message_view));
        gtk_text_buffer_set_text(buffer, status.c_str(), -1);
        GtkTextIter end;
        gtk_text_buffer_get_end_iter(buffer, &end);
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(app->message_view), &end, 0.0, FALSE, 0.0, 0.0);
    }

    return G_SOURCE_CONTINUE;
}

gboolean on_close_request(GtkWindow*, gpointer data)
{
    App* app = static_cast<App*>(data);
    if (app->tick_source) {
        g_source_remove(app->tick_source);
        app->tick_source = 0;
    }
    if (app->save_source) {
        g_source_remove(app->save_source);
        app->save_source = 0;
    }
    save_config(app);
    app->controller->stop();
    return FALSE;
}

void on_window_destroy(GtkWidget*, gpointer data)
{
    App* app = static_cast<App*>(data);
    app->window = nullptr;
}

// ---------------------------------------------------------------- pages

GtkWidget* build_home(App* app)
{
    GtkWidget* page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16);
    gtk_widget_set_margin_top(page, 16);
    gtk_widget_set_margin_bottom(page, 16);
    gtk_widget_set_margin_start(page, 16);
    gtk_widget_set_margin_end(page, 16);
    gtk_widget_set_vexpand(page, TRUE);

    GtkWidget* address_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);

    app->host_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->host_entry), "Host");
    gtk_widget_set_hexpand(app->host_entry, TRUE);
    gtk_entry_set_activates_default(GTK_ENTRY(app->host_entry), TRUE);
    g_signal_connect(app->host_entry, "changed", G_CALLBACK(on_entry_changed), app);
    gtk_box_append(GTK_BOX(address_row), app->host_entry);

    app->port_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(app->port_entry), "Port");
    gtk_entry_set_input_purpose(GTK_ENTRY(app->port_entry), GTK_INPUT_PURPOSE_NUMBER);
    gtk_entry_set_max_length(GTK_ENTRY(app->port_entry), 5);
    gtk_widget_set_size_request(app->port_entry, 84, -1);
    gtk_entry_set_activates_default(GTK_ENTRY(app->port_entry), TRUE);
    gtk_editable_set_text(GTK_EDITABLE(app->port_entry), "65530");
    g_signal_connect(app->port_entry, "changed", G_CALLBACK(on_entry_changed), app);
    gtk_box_append(GTK_BOX(address_row), app->port_entry);

    gtk_box_append(GTK_BOX(page), address_row);

    app->play_button = gtk_button_new();
    gtk_widget_add_css_class(app->play_button, "circular");
    gtk_widget_add_css_class(app->play_button, "suggested-action");
    gtk_widget_set_size_request(app->play_button, 96, 96);
    gtk_widget_set_halign(app->play_button, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(app->play_button, GTK_ALIGN_CENTER);
    app->play_image = gtk_image_new_from_icon_name("media-playback-start-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(app->play_image), 44);
    gtk_button_set_child(GTK_BUTTON(app->play_button), app->play_image);
    g_signal_connect(app->play_button, "clicked", G_CALLBACK(on_play_clicked), app);
    gtk_box_append(GTK_BOX(page), app->play_button);

    GtkWidget* frame = gtk_frame_new(nullptr);
    gtk_widget_set_vexpand(frame, TRUE);

    GtkWidget* scrolled = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scrolled), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);

    app->message_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(app->message_view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(app->message_view), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(app->message_view), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(app->message_view), 12);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(app->message_view), 12);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(app->message_view), 12);
    gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(app->message_view), 12);

    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scrolled), app->message_view);
    gtk_frame_set_child(GTK_FRAME(frame), scrolled);
    gtk_box_append(GTK_BOX(page), frame);

    GtkWidget* clamp = adw_clamp_new();
    adw_clamp_set_maximum_size(ADW_CLAMP(clamp), 520);
    adw_clamp_set_child(ADW_CLAMP(clamp), page);
    gtk_widget_set_vexpand(clamp, TRUE);
    return clamp;
}

GtkWidget* build_audio(App* app)
{
    GtkWidget* page = adw_preferences_page_new();

    GtkWidget* track_group = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(track_group), "Audio Track");
    adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(track_group));

    app->volume_row = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(app->volume_row), "Volume (Linear Gain)");
    app->volume_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, 2.0, 0.01);
    gtk_range_set_value(GTK_RANGE(app->volume_scale), 1.0);
    gtk_scale_set_draw_value(GTK_SCALE(app->volume_scale), FALSE);
    gtk_widget_set_size_request(app->volume_scale, 180, -1);
    gtk_widget_set_valign(app->volume_scale, GTK_ALIGN_CENTER);
    g_signal_connect(app->volume_scale, "value-changed", G_CALLBACK(on_volume_changed), app);
    adw_action_row_add_suffix(ADW_ACTION_ROW(app->volume_row), app->volume_scale);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(track_group), app->volume_row);

    app->latency_row = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(app->latency_row), "Buffer Latency");
    app->latency_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 20.0, 1000.0, 10.0);
    gtk_range_set_value(GTK_RANGE(app->latency_scale), 200.0);
    gtk_scale_set_draw_value(GTK_SCALE(app->latency_scale), FALSE);
    gtk_widget_set_size_request(app->latency_scale, 180, -1);
    gtk_widget_set_valign(app->latency_scale, GTK_ALIGN_CENTER);
    g_signal_connect(app->latency_scale, "value-changed", G_CALLBACK(on_latency_changed), app);
    adw_action_row_add_suffix(ADW_ACTION_ROW(app->latency_row), app->latency_scale);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(track_group), app->latency_row);

    GtkWidget* effect_group = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(effect_group), "Audio Effect");
    adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(effect_group));

    app->mute_row = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(app->mute_row), "Mute");
    g_signal_connect(app->mute_row, "notify::active", G_CALLBACK(on_mute_changed), app);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(effect_group), app->mute_row);

    return page;
}

GtkWidget* build_settings(App* app)
{
    GtkWidget* page = adw_preferences_page_new();

    GtkWidget* connection_group = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(connection_group), "Connection");
    adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(connection_group));

    app->device_row = adw_entry_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(app->device_row), "ALSA Device");
    gtk_editable_set_text(GTK_EDITABLE(app->device_row), "default");
    g_signal_connect(app->device_row, "changed", G_CALLBACK(on_entry_changed), app);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(connection_group), app->device_row);

    app->reconnect_switch = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(app->reconnect_switch), "Auto Reconnect");
    adw_switch_row_set_active(ADW_SWITCH_ROW(app->reconnect_switch), TRUE);
    g_signal_connect(app->reconnect_switch, "notify::active", G_CALLBACK(on_reconnect_changed), app);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(connection_group), app->reconnect_switch);

    app->retry_row = adw_spin_row_new_with_range(1.0, 60.0, 1.0);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(app->retry_row), "Retry Delay (seconds)");
    adw_spin_row_set_value(ADW_SPIN_ROW(app->retry_row), 2.0);
    g_signal_connect(app->retry_row, "notify::value", G_CALLBACK(on_retry_changed), app);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(connection_group), app->retry_row);

    GtkWidget* startup_group = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(startup_group), "Startup");
    adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(startup_group));

    app->autostart_switch = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(app->autostart_switch), "Auto Start Playback When App Starts");
    g_signal_connect(app->autostart_switch, "notify::active", G_CALLBACK(on_setting_changed), app);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(startup_group), app->autostart_switch);

    GtkWidget* about_group = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(about_group), "About");
    adw_preferences_page_add(ADW_PREFERENCES_PAGE(page), ADW_PREFERENCES_GROUP(about_group));

    GtkWidget* version_row = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(version_row), "Version");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(version_row), kAppVersion);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(about_group), version_row);

    GtkWidget* source_row = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(source_row), "Source");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(source_row), "github.com/mkckr0/audio-share");
    GtkWidget* link = gtk_link_button_new_with_label("https://github.com/mkckr0/audio-share", "Open");
    gtk_widget_set_valign(link, GTK_ALIGN_CENTER);
    adw_action_row_add_suffix(ADW_ACTION_ROW(source_row), link);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(about_group), source_row);

    return page;
}

// ---------------------------------------------------------------- window

void activate(GApplication* application, gpointer data)
{
    App* app = static_cast<App*>(data);
    if (app->window) {
        gtk_window_unminimize(GTK_WINDOW(app->window));
        gtk_window_present(GTK_WINDOW(app->window));
        return;
    }

    GtkWidget* window = adw_application_window_new(GTK_APPLICATION(application));
    app->window = window;
    gtk_window_set_title(GTK_WINDOW(window), "Audio Share");
    gtk_window_set_default_size(GTK_WINDOW(window), 400, 800);

    GtkWidget* toolbar_view = adw_toolbar_view_new();

    GtkWidget* header = adw_header_bar_new();
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), adw_window_title_new("Audio Share", nullptr));
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(toolbar_view), header);

    GtkWidget* stack = adw_view_stack_new();
    AdwViewStackPage* home_page = adw_view_stack_add_titled(ADW_VIEW_STACK(stack), build_home(app), "home", "Home");
    adw_view_stack_page_set_icon_name(home_page, "go-home-symbolic");
    AdwViewStackPage* audio_page = adw_view_stack_add_titled(ADW_VIEW_STACK(stack), build_audio(app), "audio", "Audio");
    adw_view_stack_page_set_icon_name(audio_page, "audio-volume-high-symbolic");
    AdwViewStackPage* settings_page = adw_view_stack_add_titled(ADW_VIEW_STACK(stack), build_settings(app), "settings", "Settings");
    adw_view_stack_page_set_icon_name(settings_page, "emblem-system-symbolic");
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(toolbar_view), stack);

    GtkWidget* switcher = adw_view_switcher_new();
    adw_view_switcher_set_policy(ADW_VIEW_SWITCHER(switcher), ADW_VIEW_SWITCHER_POLICY_WIDE);
    adw_view_switcher_set_stack(ADW_VIEW_SWITCHER(switcher), ADW_VIEW_STACK(stack));
    GtkWidget* bottom_bar = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_margin_top(bottom_bar, 6);
    gtk_widget_set_margin_bottom(bottom_bar, 6);
    gtk_box_append(GTK_BOX(bottom_bar), switcher);
    adw_toolbar_view_add_bottom_bar(ADW_TOOLBAR_VIEW(toolbar_view), bottom_bar);

    adw_application_window_set_content(ADW_APPLICATION_WINDOW(window), toolbar_view);

    load_config(app);
    apply_volume(app);
    apply_latency(app);
    app->controller->set_auto_reconnect(adw_switch_row_get_active(ADW_SWITCH_ROW(app->reconnect_switch)));
    app->controller->set_retry_delay(int(adw_spin_row_get_value(ADW_SPIN_ROW(app->retry_row))));

    g_signal_connect(window, "close-request", G_CALLBACK(on_close_request), app);
    g_signal_connect(window, "destroy", G_CALLBACK(on_window_destroy), app);
    app->tick_source = g_timeout_add(200, on_tick, app);

    gtk_window_present(GTK_WINDOW(window));

    if (adw_switch_row_get_active(ADW_SWITCH_ROW(app->autostart_switch))) {
        start_playback(app);
    }
}

}  // namespace

int main(int argc, char** argv)
{
    g_set_application_name("Audio Share");

    ClientController controller;
    App app;
    app.controller = &controller;

    AdwApplication* application = adw_application_new("io.github.mkckr0.AudioShare", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(application, "activate", G_CALLBACK(activate), &app);

    const int status = g_application_run(G_APPLICATION(application), argc, argv);
    g_object_unref(application);
    return status;
}
