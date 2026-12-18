/*
 * Tiku Operating System v0.06
 * Simple. Persistent. Intelligent.
 * http://tiku-os.org
 *
 * Authors: Ambuj Varshney <ambuj@tiku-os.org>
 *
 * widgets_more.h - Desktop widget controls and state
 *
 * Defines the snapshots and commands for the time, desk, media, home and
 * telemetry widgets.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef SURFACE_WIDGETS_MORE_H_
#define SURFACE_WIDGETS_MORE_H_

/*---------------------------------------------------------------------------*/
/* INCLUDES                                                                  */
/*---------------------------------------------------------------------------*/

#include "tiku_window.h"
#include <stddef.h>
#include <stdint.h>

/*---------------------------------------------------------------------------*/
/* POMODORO / FOCUS TIMER                                                    */
/*---------------------------------------------------------------------------*/

/** @brief Snapshot of the floating Pomodoro widget state. */
typedef struct {
    int open;
    int mode;    /**< 0 focus, 1 short break, 2 long break */
    int state;   /**< 0 idle, 1 running, 2 paused, 3 done */
    int remaining_sec;
    int total_sec;
    int completed;
} surface_pomodoro_status_t;

/** @brief Open or raise the floating Pomodoro desktop widget. */
tiku_window_t *surface_pomodoro_widget_open(tiku_workspace_t *workspace,
                                            tiku_rect_t area, int *dirty,
                                            const char *path);
/** @brief Advance the Pomodoro countdown timer on each desktop turn. */
void surface_pomodoro_widget_tick(int64_t now);
/** @brief Copy live Pomodoro state on the desktop thread. */
void surface_pomodoro_widget_status(surface_pomodoro_status_t *out);
/** @brief Switch Pomodoro mode: 0=focus, 1=short, 2=long. */
void surface_pomodoro_widget_set_mode(int mode);
/** @brief Control Pomodoro: 0=pause, 1=start, 2=reset, 3=toggle. */
void surface_pomodoro_widget_action(int act);
/** @brief Override remaining countdown seconds (1..7200). */
void surface_pomodoro_widget_set_remaining(int sec);
/** @brief Override completed Pomodoro session count (0..999). */
void surface_pomodoro_widget_set_completed(int count);
/** @brief Close the Pomodoro widget if open. */
void surface_pomodoro_widget_close(void);

/*---------------------------------------------------------------------------*/
/* WORLD CLOCK                                                               */
/*---------------------------------------------------------------------------*/

/** @brief Snapshot of the floating World Clock widget state. */
typedef struct {
    int  open;
    int  use_24h;
    int  count;
    char cities[160];
    char summary[160];
} surface_worldclock_status_t;

/** @brief Open or raise the floating World Clock desktop widget. */
tiku_window_t *surface_worldclock_widget_open(tiku_workspace_t *workspace,
                                              tiku_rect_t area, int *dirty,
                                              const char *path);
/** @brief Refresh World Clock once per displayed minute. */
void surface_worldclock_widget_tick(int64_t now);
/** @brief Copy live World Clock state on the desktop thread. */
void surface_worldclock_widget_status(surface_worldclock_status_t *out);
/** @brief Validate space-separated "Label:+H[:MM]" city entries (1..4). */
int surface_worldclock_validate_cities(const char *raw, size_t len);
/** @brief Switch World Clock between 12h (0) and 24h (1). */
void surface_worldclock_widget_set_24h(int use_24h);
/** @brief Replace World Clock cities from a validated specification string. */
int surface_worldclock_widget_set_cities(const char *spec);
/** @brief Close the World Clock widget if open. */
void surface_worldclock_widget_close(void);

/*---------------------------------------------------------------------------*/
/* KITCHEN / LAB COUNTDOWN TIMERS                                            */
/*---------------------------------------------------------------------------*/

/** @brief Snapshot of the floating Timers widget state. */
typedef struct {
    int  open;
    int  running_count;
    int  done_count;
    char slots[160];
} surface_timer_status_t;

/** @brief Open or raise the floating Timers desktop widget. */
tiku_window_t *surface_timer_widget_open(tiku_workspace_t *workspace,
                                         tiku_rect_t area, int *dirty,
                                         const char *path);
/** @brief Advance all active countdown timers on each desktop turn. */
void surface_timer_widget_tick(int64_t now);
/** @brief Copy live Timers state on the desktop thread. */
void surface_timer_widget_status(surface_timer_status_t *out);
/** @brief Validate "<1..3>:<sec>[:<label>]" timer assignment string. */
int surface_timer_validate_set(const char *raw, size_t len);
/** @brief Validate "<start|pause|reset|toggle>:<1..3>" action string. */
int surface_timer_validate_action(const char *raw, size_t len);
/** @brief Configure one timer slot from a validated "<slot>:<sec>[:<label>]" command. */
int surface_timer_widget_apply_set(const char *spec);
/** @brief Execute a validated timer slot action ("start:1", "toggle:2", etc.). */
int surface_timer_widget_apply_action(const char *cmd);
/** @brief Close the Timers widget if open. */
void surface_timer_widget_close(void);

/*---------------------------------------------------------------------------*/
/* STOPWATCH AND LAP TIMER                                                   */
/*---------------------------------------------------------------------------*/

/** @brief Snapshot of the floating Stopwatch widget state. */
typedef struct {
    int      open;
    int      state;   /**< 0 idle, 1 running, 2 paused */
    int      lap_count;
    uint32_t elapsed_ms;
    char     laps[160];
} surface_stopwatch_status_t;

/** @brief Open or raise the floating Stopwatch desktop widget. */
tiku_window_t *surface_stopwatch_widget_open(tiku_workspace_t *workspace,
                                             tiku_rect_t area, int *dirty,
                                             const char *path);
/** @brief Refresh Stopwatch readout while running. */
void surface_stopwatch_widget_tick(int64_t now);
/** @brief Copy live Stopwatch state on the desktop thread. */
void surface_stopwatch_widget_status(surface_stopwatch_status_t *out);
/** @brief Control Stopwatch: 0=stop, 1=start, 2=reset, 3=toggle, 4=lap. */
void surface_stopwatch_widget_action(int act);
/** @brief Close the Stopwatch widget if open. */
void surface_stopwatch_widget_close(void);

/*---------------------------------------------------------------------------*/
/* CHECKLIST / TO-DO                                                         */
/*---------------------------------------------------------------------------*/

/** @brief Snapshot of the floating Checklist widget state. */
typedef struct {
    int  open;
    int  count;
    int  done_count;
    char items[224];
} surface_todo_status_t;

/** @brief Open or raise the floating Checklist desktop widget. */
tiku_window_t *surface_todo_widget_open(tiku_workspace_t *workspace,
                                        tiku_rect_t area, int *dirty,
                                        const char *path);
/** @brief Periodic desktop turn hook for the Checklist widget. */
void surface_todo_widget_tick(int64_t now);
/** @brief Copy live Checklist state on the desktop thread. */
void surface_todo_widget_status(surface_todo_status_t *out);
/** @brief Replace Checklist items from newline or semicolon-separated text. */
int surface_todo_widget_set_items(const char *spec);
/** @brief Append one unchecked item to the Checklist. */
int surface_todo_widget_add(const char *text);
/** @brief Toggle done state on 1-based item index @p idx. */
int surface_todo_widget_toggle(int idx);
/** @brief Remove all checked items from the Checklist. */
void surface_todo_widget_clear_done(void);
/** @brief Close the Checklist widget if open. */
void surface_todo_widget_close(void);

/*---------------------------------------------------------------------------*/
/* TALLY AND HABIT COUNTER                                                   */
/*---------------------------------------------------------------------------*/

/** @brief Snapshot of the floating Tally Counter widget state. */
typedef struct {
    int  open;
    int  active;   /**< 1..4 */
    int  step;     /**< 1, 5 or 10 */
    int  value;
    int  goal;
    char name[20];
    char slots[160];
} surface_counter_status_t;

/** @brief Open or raise the floating Tally Counter desktop widget. */
tiku_window_t *surface_counter_widget_open(tiku_workspace_t *workspace,
                                           tiku_rect_t area, int *dirty,
                                           const char *path);
/** @brief Periodic desktop turn hook for the Tally Counter widget. */
void surface_counter_widget_tick(int64_t now);
/** @brief Copy live Tally Counter state on the desktop thread. */
void surface_counter_widget_status(surface_counter_status_t *out);
/** @brief Validate space-separated "Name:Val:Goal" counter slots (1..4). */
int surface_counter_validate_slots(const char *raw, size_t len);
/** @brief Select active counter slot (1..4). */
void surface_counter_widget_set_active(int slot1);
/** @brief Set active counter slot value (-9999..99999). */
void surface_counter_widget_set_value(int value);
/** @brief Set active counter slot goal (0..99999). */
void surface_counter_widget_set_goal(int goal);
/** @brief Replace counter slots from a validated "Name:Val:Goal ..." string. */
int surface_counter_widget_set_slots(const char *spec);
/** @brief Close the Tally Counter widget if open. */
void surface_counter_widget_close(void);

/*---------------------------------------------------------------------------*/
/* TOUCH SKETCHPAD                                                           */
/*---------------------------------------------------------------------------*/

/** @brief Snapshot of the floating Sketchpad widget state. */
typedef struct {
    int      open;
    int      color;   /**< 0..5 */
    int      brush;   /**< 1=thin, 2=thick */
    uint32_t strokes;
} surface_sketch_status_t;

/** @brief Open or raise the floating Touch Sketchpad desktop widget. */
tiku_window_t *surface_sketch_widget_open(tiku_workspace_t *workspace,
                                          tiku_rect_t area, int *dirty,
                                          const char *path);
/** @brief Periodic desktop turn hook for the Touch Sketchpad widget. */
void surface_sketch_widget_tick(int64_t now);
/** @brief Copy live Touch Sketchpad state on the desktop thread. */
void surface_sketch_widget_status(surface_sketch_status_t *out);
/** @brief Set Sketchpad active pen color index (0..5). */
void surface_sketch_widget_set_color(int color);
/** @brief Set Sketchpad brush size (1=thin, 2=thick). */
void surface_sketch_widget_set_brush(int brush);
/** @brief Clear the Sketchpad canvas. */
void surface_sketch_widget_clear(void);
/** @brief Close the Sketchpad widget if open. */
void surface_sketch_widget_close(void);

/*---------------------------------------------------------------------------*/
/* NOW PLAYING / MEDIA CONTROLLER                                            */
/*---------------------------------------------------------------------------*/

/** @brief Snapshot of the floating Now Playing widget state. */
typedef struct {
    int  open;
    int  state;    /**< 0 stopped, 1 playing, 2 paused */
    int  pos_sec;
    int  dur_sec;
    int  volume;   /**< 0..100 */
    char title[40];
    char artist[40];
    char command[24];
} surface_media_status_t;

/** @brief Open or raise the floating Now Playing desktop widget. */
tiku_window_t *surface_media_widget_open(tiku_workspace_t *workspace,
                                         tiku_rect_t area, int *dirty,
                                         const char *path);
/** @brief Advance playback progress and equalizer bar animation while playing. */
void surface_media_widget_tick(int64_t now);
/** @brief Copy live Now Playing state on the desktop thread. */
void surface_media_widget_status(surface_media_status_t *out);
/** @brief Validate "<pos>/<dur>" media progress string. */
int surface_media_validate_progress(const char *raw, size_t len,
                                    int *pos_out, int *dur_out);
/** @brief Update track title text. */
void surface_media_widget_set_title(const char *title);
/** @brief Update artist/album subtitle text. */
void surface_media_widget_set_artist(const char *artist);
/** @brief Set playback state: 0=stopped, 1=playing, 2=paused, 3=toggle. */
void surface_media_widget_set_state(int state);
/** @brief Set track position and duration in seconds. */
void surface_media_widget_set_progress(int pos_sec, int dur_sec);
/** @brief Set output volume percentage (0..100). */
void surface_media_widget_set_volume(int vol);
/** @brief Execute or record a transport command ("play", "pause", "next", "prev", "clear"). */
void surface_media_widget_command(const char *cmd);
/** @brief Close the Now Playing widget if open. */
void surface_media_widget_close(void);

/*---------------------------------------------------------------------------*/
/* SMART HOME / ENVIRONMENT CONTROL                                          */
/*---------------------------------------------------------------------------*/

/** @brief Snapshot of the floating Smart Home widget state. */
typedef struct {
    int  open;
    int  temp_c;
    int  humidity;
    int  co2_ppm;
    int  active_count;
    char room[24];
    char devices[160];
} surface_smarthome_status_t;

/** @brief Open or raise the floating Smart Home desktop widget. */
tiku_window_t *surface_smarthome_widget_open(tiku_workspace_t *workspace,
                                             tiku_rect_t area, int *dirty,
                                             const char *path);
/** @brief Periodic desktop turn hook for the Smart Home widget. */
void surface_smarthome_widget_tick(int64_t now);
/** @brief Copy live Smart Home state on the desktop thread. */
void surface_smarthome_widget_status(surface_smarthome_status_t *out);
/** @brief Validate "<tempC>:<hum%>[:<co2ppm>]" climate reading. */
int surface_smarthome_validate_climate(const char *raw, size_t len,
                                       int *temp_out, int *hum_out,
                                       int *co2_out);
/** @brief Validate space-separated "Name:0|1:pct" device entries (1..4). */
int surface_smarthome_validate_devices(const char *raw, size_t len);
/** @brief Set Smart Home room header name. */
void surface_smarthome_widget_set_room(const char *room);
/** @brief Set room climate telemetry (temp_c, humidity 0..100, co2_ppm). */
void surface_smarthome_widget_set_climate(int temp_c, int hum, int co2);
/** @brief Replace up to 4 Smart Home device tiles. */
int surface_smarthome_widget_set_devices(const char *spec);
/** @brief Toggle a Smart Home device by 1-based index, name, "all_off", or "all_on". */
int surface_smarthome_widget_toggle(const char *target);
/** @brief Close the Smart Home widget if open. */
void surface_smarthome_widget_close(void);

/*---------------------------------------------------------------------------*/
/* LIVE TELEMETRY SPARKLINE / SENSOR MONITOR                                 */
/*---------------------------------------------------------------------------*/

/** @brief Snapshot of the floating Telemetry widget state. */
typedef struct {
    int  open;
    int  channel;   /**< 0=heap, 1=custom */
    int  count;
    int  latest;
    int  min_val;
    int  max_val;
    char label[24];
    char unit[12];
} surface_telemetry_status_t;

/** @brief Open or raise the floating Telemetry Sparkline desktop widget. */
tiku_window_t *surface_telemetry_widget_open(tiku_workspace_t *workspace,
                                             tiku_rect_t area, int *dirty,
                                             const char *path);
/** @brief Sample live board heap telemetry once per second when on the heap channel. */
void surface_telemetry_widget_tick(int64_t now);
/** @brief Copy live Telemetry widget state on the desktop thread. */
void surface_telemetry_widget_status(surface_telemetry_status_t *out);
/** @brief Select telemetry channel: 0=heap, 1=custom. */
void surface_telemetry_widget_set_channel(int channel);
/** @brief Set custom telemetry channel label. */
void surface_telemetry_widget_set_label(const char *label);
/** @brief Set custom telemetry channel unit suffix. */
void surface_telemetry_widget_set_unit(const char *unit);
/** @brief Push a numeric sample into the custom telemetry sparkline ring. */
void surface_telemetry_widget_push(int sample);
/** @brief Clear all samples on the custom telemetry channel. */
void surface_telemetry_widget_clear(void);
/** @brief Close the Telemetry widget if open. */
void surface_telemetry_widget_close(void);

#endif /* SURFACE_WIDGETS_MORE_H_ */
