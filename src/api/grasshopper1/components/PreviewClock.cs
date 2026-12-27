using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using Rhino;

namespace opennest_2
{
    /// <summary>
    /// Draws the progress of all running solvers, at most one drawing at a time. The next drawing
    /// starts only after the window has been idle, thus after it has handled its keys, and after a
    /// pause as long as the last drawing took, at least LEAST ms.
    /// </summary>
    public static class PreviewClock
    {
        // Milliseconds. While a dialog is open the window is never idle; the clock goes on after
        // LATE.
        private const double LEAST = 120;
        private const double MOST = 5000;
        private const double LATE = 2000;
        private static readonly object _lock = new object();
        private static Dictionary<object, Func<bool>> _updates =
            new Dictionary<object, Func<bool>>();
        private static readonly HashSet<Action> _repaints = new HashSet<Action>();
        private static readonly System.Timers.Timer _next = OneShot(Post);
        private static readonly System.Timers.Timer _late = OneShot(End);
        private static readonly Stopwatch _drawing = new Stopwatch();
        private static readonly Stopwatch _pause = Stopwatch.StartNew();
        private static double _pauseLength;
        private static bool _busy; // from the request of a drawing to its end

        /// <summary>Asks for a drawing, from any thread; a later request of the same component
        /// replaces one that still waits. On the UI thread <paramref name="update"/> takes over the
        /// new state and returns true when the Rhino views have to be drawn, then
        /// <paramref name="repaint"/> runs, once for all components that give the same
        /// one.</summary>
        public static void Ask(object component, Func<bool> update, Action repaint = null)
        {
            lock (_lock)
            {
                _updates[component] = update;

                if (repaint != null)
                    _repaints.Add(repaint);

                if (!_busy)
                    Arm();
            }
        }

        private static System.Timers.Timer OneShot(Action action)
        {
            System.Timers.Timer timer = new System.Timers.Timer { AutoReset = false };
            timer.Elapsed += (sender, e) => action();

            return timer;
        }

        private static void Arm()
        {
            _busy = true;
            _next.Interval = Math.Max(1, _pauseLength - _pause.Elapsed.TotalMilliseconds);
            _next.Start();
        }

        private static void Post() => RhinoApp.InvokeOnUiThread((Action)Draw);

        private static void Draw()
        {
            Dictionary<object, Func<bool>> updates;
            List<Action> repaints;

            lock (_lock)
            {
                updates = _updates;
                _updates = new Dictionary<object, Func<bool>>();
                repaints = _repaints.ToList();
                _repaints.Clear();
                _drawing.Restart();
            }

            bool views = false;

            foreach (Func<bool> update in updates.Values)
                Try(() => views |= update());

            foreach (Action repaint in repaints)
                Try(repaint);

            if (views)
                Try(() => RhinoDoc.ActiveDoc?.Views.Redraw());

            RhinoApp.Idle += OnIdle;
            _late.Interval = LATE;
            _late.Start();
        }

        private static void Try(Action action)
        {
            try
            {
                action();
            }
            catch (Exception e)
            {
                RhinoApp.WriteLine(e.ToString());
            }
        }

        private static void OnIdle(object sender, EventArgs e)
        {
            RhinoApp.Idle -= OnIdle;
            _late.Stop();
            End();
        }

        private static void End()
        {
            lock (_lock)
            {
                if (!_drawing.IsRunning)
                    return;

                _drawing.Stop();
                _pauseLength = Math.Min(MOST, Math.Max(LEAST, _drawing.Elapsed.TotalMilliseconds));
                _pause.Restart();
                _busy = false;

                if (_updates.Count > 0)
                    Arm();
            }
        }
    }
}
