#include "window_options.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr char kWindowState[] = "nauvim-window-state";
constexpr auto kManagedSize =
    GDK_WINDOW_STATE_MAXIMIZED | GDK_WINDOW_STATE_FULLSCREEN | GDK_WINDOW_STATE_TILED;

struct WindowState {
  GdkGeometry grid = {};
  WindowMode pending_mode = WindowMode::windowed;
  guint timeout = 0;
  bool configured = false;
  bool first_frame = false;
};

GdkWindowState native_state(GtkWindow* window) {
  auto* native = gtk_widget_get_window(GTK_WIDGET(window));
  return native ? gdk_window_get_state(native) : static_cast<GdkWindowState>(0);
}

void apply_grid_hints(GtkWindow* window, WindowState& state, GdkWindowState flags) {
  if (state.grid.width_inc == 0) return;

  // X11 window managers can apply resize increments to the maximized size.
  auto hints = GDK_HINT_BASE_SIZE | GDK_HINT_MIN_SIZE;
  if (state.pending_mode != WindowMode::maximized && !(flags & GDK_WINDOW_STATE_MAXIMIZED))
    hints |= GDK_HINT_RESIZE_INC;

  gtk_window_set_geometry_hints(window, nullptr, &state.grid, static_cast<GdkWindowHints>(hints));
}

void cancel_pending(WindowState& state) {
  if (state.timeout != 0) g_source_remove(state.timeout);
  state.timeout = 0;
  state.pending_mode = WindowMode::windowed;
}

gboolean state_changed(GtkWidget* widget, GdkEventWindowState* event, gpointer data) {
  auto& state = *static_cast<WindowState*>(data);
  const bool pending_maximize = state.pending_mode == WindowMode::maximized;

  if (event->new_window_state & (GDK_WINDOW_STATE_MAXIMIZED | GDK_WINDOW_STATE_FULLSCREEN))
    cancel_pending(state);

  if ((event->changed_mask & GDK_WINDOW_STATE_MAXIMIZED) ||
      (pending_maximize && state.pending_mode != WindowMode::maximized))
    apply_grid_hints(GTK_WINDOW(widget), state, event->new_window_state);

  return FALSE;
}

void destroyed(GtkWidget*, gpointer data) {
  cancel_pending(*static_cast<WindowState*>(data));
}

WindowState& window_state(GtkWindow* window) {
  auto* state = static_cast<WindowState*>(g_object_get_data(G_OBJECT(window), kWindowState));
  if (!state) {
    state = new WindowState;
    g_object_set_data_full(G_OBJECT(window), kWindowState, state, [](gpointer data) {
      delete static_cast<WindowState*>(data);
    });
    g_signal_connect(window, "window-state-event", G_CALLBACK(state_changed), state);
    g_signal_connect(window, "destroy", G_CALLBACK(destroyed), state);
  }

  return *state;
}

void request_mode(GtkWindow* window, WindowState& state, WindowMode mode) {
  state.pending_mode = mode;
  apply_grid_hints(window, state, native_state(window));

  // A denied request must not disable ordinary cell snapping permanently.
  state.timeout = g_timeout_add_full(G_PRIORITY_DEFAULT, 2500, [](gpointer data) -> gboolean {
    auto* window = GTK_WINDOW(data);
    auto& state = window_state(window);
    state.timeout = 0;
    state.pending_mode = WindowMode::windowed;
    apply_grid_hints(window, state, native_state(window));
    return G_SOURCE_REMOVE;
  }, g_object_ref(window), g_object_unref);

  if (mode == WindowMode::maximized) gtk_window_maximize(window);
  else gtk_window_fullscreen(window);
}
}  // namespace

bool nauvim_window_mode_pending(GtkWindow* window) {
  auto* state = static_cast<WindowState*>(g_object_get_data(G_OBJECT(window), kWindowState));
  return state && state->pending_mode != WindowMode::windowed;
}

void nauvim_configure_window(GtkWindow* window, const WindowOptions& options) {
  auto& state = window_state(window);
  cancel_pending(state);
  gtk_window_set_decorated(window, options.decorated);
  if (std::isfinite(options.opacity) && options.opacity >= 0 && options.opacity <= 1)
    gtk_widget_set_opacity(GTK_WIDGET(window), options.opacity);

  if (options.width > 0 || options.height > 0) {
    int width, height;
    gtk_window_get_size(window, &width, &height);
    if (options.width > 0) width = options.width;
    if (options.height > 0) height = options.height;
    gtk_window_resize(window, width, height);
  }

  if (options.mode != WindowMode::windowed)
    request_mode(window, state, options.mode);
  else
    apply_grid_hints(window, state, native_state(window));

  // GTK uses the requested mode when it maps the window for the first time.
  if (state.configured) return;
  state.configured = true;
  if (state.first_frame) gtk_widget_show(GTK_WIDGET(window));
}

void nauvim_window_first_frame(GtkWindow* window) {
  auto& state = window_state(window);
  if (state.first_frame) return;
  state.first_frame = true;
  if (state.configured) gtk_widget_show(GTK_WIDGET(window));
}

void nauvim_configure_grid(GtkWindow* window, const GdkGeometry& grid) {
  auto& state = window_state(window);
  state.grid = grid;

  const auto flags = native_state(window);
  apply_grid_hints(window, state, flags);
  if (state.pending_mode != WindowMode::windowed ||
      !gtk_widget_get_realized(GTK_WIDGET(window)) || (flags & kManagedSize))
    return;

  int width, height;
  gtk_window_get_size(window, &width, &height);
  const int snapped_width = grid.base_width +
      std::max(1, (width - grid.base_width) / grid.width_inc) * grid.width_inc;
  const int snapped_height = std::max(grid.min_height, grid.base_height +
      std::max(1, (height - grid.base_height) / grid.height_inc) * grid.height_inc);
  if (width != snapped_width || height != snapped_height)
    gtk_window_resize(window, snapped_width, snapped_height);
}
