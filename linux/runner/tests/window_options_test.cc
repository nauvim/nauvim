#include "window_options.h"

#include <cmath>

#if defined(NAUVIM_TEST_X11) && defined(GDK_WINDOWING_X11)
#include <gdk/gdkx.h>
#include <X11/Xutil.h>
#endif

namespace {
void appearance_and_dimensions() {
  GtkWindow* window = GTK_WINDOW(gtk_window_new(GTK_WINDOW_TOPLEVEL));
  gtk_window_set_default_size(window, 1280, 720);
  WindowOptions options;
  options.width = 960;
  options.decorated = false;
  options.opacity = 0.75;
  nauvim_configure_window(window, options);
  int width, height;
  gtk_window_get_size(window, &width, &height);
  g_assert_cmpint(width, ==, 960);
  g_assert_cmpint(height, ==, 720);
  g_assert_false(gtk_window_get_decorated(window));
  g_assert_true(std::abs(gtk_widget_get_opacity(GTK_WIDGET(window)) - 0.75) < 0.005);
  g_assert_true(gtk_window_get_accept_focus(window));
  g_assert_false(nauvim_window_mode_pending(window));

  nauvim_configure_window(window, WindowOptions{});
  gtk_window_get_size(window, &width, &height);
  g_assert_cmpint(width, ==, 960);
  g_assert_cmpint(height, ==, 720);
  g_assert_true(gtk_window_get_decorated(window));
  g_assert_cmpfloat(gtk_widget_get_opacity(GTK_WIDGET(window)), ==, 1.0);
  gtk_widget_destroy(GTK_WIDGET(window));
}

void emit_window_state(GtkWindow* window, GdkWindowState changed, GdkWindowState state) {
  GdkEventWindowState event = {};
  event.type = GDK_WINDOW_STATE;
  event.changed_mask = changed;
  event.new_window_state = state;
  gboolean handled = FALSE;
  g_signal_emit_by_name(window, "window-state-event", &event, &handled);
}

void startup_transition() {
  const WindowMode modes[] = {WindowMode::maximized, WindowMode::fullscreen};
  for (const auto mode : modes) {
    GtkWindow* window = GTK_WINDOW(gtk_window_new(GTK_WINDOW_TOPLEVEL));
    WindowOptions options;
    options.mode = mode;
    nauvim_configure_window(window, options);
    g_assert_true(nauvim_window_mode_pending(window));

    const auto flag = mode == WindowMode::maximized
        ? GDK_WINDOW_STATE_MAXIMIZED : GDK_WINDOW_STATE_FULLSCREEN;
    emit_window_state(window, flag, flag);
    g_assert_false(nauvim_window_mode_pending(window));

    nauvim_configure_window(window, options);
    g_assert_true(nauvim_window_mode_pending(window));
    // Destroying a window also cancels the outstanding mode timeout.
    gtk_widget_destroy(GTK_WIDGET(window));
  }
}

void waits_for_configuration_and_first_frame() {
  const WindowMode modes[] = {WindowMode::windowed, WindowMode::maximized,
                              WindowMode::fullscreen};
  const bool orders[] = {false, true};
  for (const auto mode : modes) {
    for (const bool frame_first : orders) {
      GtkWindow* window = GTK_WINDOW(gtk_window_new(GTK_WINDOW_TOPLEVEL));
      GtkWidget* widget = GTK_WIDGET(window);
      gtk_widget_realize(widget);
      WindowOptions options;
      options.mode = mode;

      if (frame_first) {
        nauvim_window_first_frame(window);
        g_assert_false(gtk_widget_get_visible(widget));
        nauvim_configure_window(window, options);
      } else {
        nauvim_configure_window(window, options);
        g_assert_false(gtk_widget_get_visible(widget));
        nauvim_window_first_frame(window);
      }

      g_assert_true(gtk_widget_get_mapped(widget));
      gtk_widget_destroy(widget);
    }
  }
}

#if defined(NAUVIM_TEST_X11) && defined(GDK_WINDOWING_X11)
void assert_grid_hints(GtkWindow* window, bool increments) {
  auto* native = gtk_widget_get_window(GTK_WIDGET(window));
  auto* display = GDK_WINDOW_XDISPLAY(native);
  const auto xid = GDK_WINDOW_XID(native);
  XSizeHints hints = {};
  long supplied = 0;

  // Allow GTK's queued resize to publish the hints on the X11 window.
  const gint64 deadline = g_get_monotonic_time() + G_TIME_SPAN_SECOND;
  do {
    g_main_context_iteration(nullptr, FALSE);
    if (XGetWMNormalHints(display, xid, &hints, &supplied) &&
        (hints.flags & PBaseSize) && static_cast<bool>(hints.flags & PResizeInc) == increments)
      break;
    g_usleep(1000);
  } while (g_get_monotonic_time() < deadline);

  g_assert_true(hints.flags & PMinSize);
  g_assert_true(hints.flags & PBaseSize);
  g_assert_cmpint(hints.base_height, ==, 96);
  g_assert_cmpint(hints.min_height, ==, 132);
  g_assert_cmpint(static_cast<bool>(hints.flags & PResizeInc), ==, increments);
  if (increments) {
    g_assert_cmpint(hints.width_inc, ==, 9);
    g_assert_cmpint(hints.height_inc, ==, 18);
  }
}

void grid_hints_follow_maximized_state() {
  if (!GDK_IS_X11_DISPLAY(gdk_display_get_default())) {
    g_test_skip("Requires an X11 display");
    return;
  }

  GtkWindow* window = GTK_WINDOW(gtk_window_new(GTK_WINDOW_TOPLEVEL));
  GdkGeometry grid = {};
  grid.width_inc = grid.min_width = 9;
  grid.height_inc = 18;
  grid.base_height = 96;
  grid.min_height = 132;
  nauvim_configure_grid(window, grid);

  WindowOptions options;
  options.mode = WindowMode::maximized;
  options.decorated = false;
  nauvim_configure_window(window, options);
  nauvim_window_first_frame(window);
  assert_grid_hints(window, false);

  emit_window_state(window, GDK_WINDOW_STATE_MAXIMIZED, GDK_WINDOW_STATE_MAXIMIZED);
  assert_grid_hints(window, false);

  emit_window_state(window, GDK_WINDOW_STATE_MAXIMIZED, static_cast<GdkWindowState>(0));
  assert_grid_hints(window, true);
  gtk_widget_destroy(GTK_WIDGET(window));
}
#endif

void unconfirmed_startup_mode_expires() {
  GtkWindow* window = GTK_WINDOW(gtk_window_new(GTK_WINDOW_TOPLEVEL));
  WindowOptions options;
  options.mode = WindowMode::fullscreen;
  // Leave the window unmapped so no window manager confirms the request.
  nauvim_configure_window(window, options);
  const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
  while (nauvim_window_mode_pending(window) && g_get_monotonic_time() < deadline) {
    g_main_context_iteration(nullptr, FALSE);
    g_usleep(1000);
  }
  g_assert_false(nauvim_window_mode_pending(window));
  gtk_widget_destroy(GTK_WIDGET(window));
}
}  // namespace

int main(int argc, char** argv) {
  g_test_init(&argc, &argv, nullptr);
  if (!gtk_init_check(&argc, &argv)) return 77;
  // Broadway warns about its missing native cursor theme. Keep errors and
  // criticals fatal, but allow backend warnings during headless validation.
  if (g_strcmp0(g_getenv("GDK_BACKEND"), "broadway") == 0)
    g_log_set_always_fatal(static_cast<GLogLevelFlags>(G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL));
  g_test_add_func("/window/appearance_and_dimensions", appearance_and_dimensions);
  g_test_add_func("/window/startup_transition", startup_transition);
  g_test_add_func("/window/waits_for_configuration_and_first_frame",
                  waits_for_configuration_and_first_frame);
  g_test_add_func("/window/unconfirmed_startup_mode_expires", unconfirmed_startup_mode_expires);
#if defined(NAUVIM_TEST_X11) && defined(GDK_WINDOWING_X11)
  g_test_add_func("/window/grid_hints_follow_maximized_state", grid_hints_follow_maximized_state);
#endif
  return g_test_run();
}
