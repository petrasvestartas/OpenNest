using System;
using System.Collections.Generic;
using System.Drawing;
using System.Threading;
using opennest_2;
using Rhino;
using Rhino.Display;
using Rhino.Geometry;

namespace opennest_gh2.components
{
    internal static class NestSolver
    {
        // Runs a solve when the engine is free: an engine holds one solve at a time, also those of
        // Grasshopper 1. Cancelling while it waits ends in an OperationCanceledException; later,
        // stop asks the solver to end with the best layout so far.
        public static void Run(
            EngineGate engine,
            CancellationToken token,
            Action stop,
            Action solve
        )
        {
            using (SemaphoreSlim free = new SemaphoreSlim(0))
            {
                Action wake = () =>
                {
                    try
                    {
                        free.Release();
                    }
                    catch (ObjectDisposedException) { }
                };

                try
                {
                    while (!engine.TryAcquire(wake))
                        free.Wait(500, token);
                }
                catch
                {
                    engine.Dequeue(wake);
                    throw;
                }
            }

            try
            {
                using (token.Register(stop))
                    solve();
            }
            finally
            {
                engine.Release();
            }
        }
    }

    // Draws the layout in the Rhino viewport: orange during the solve, dark when it is done.
    internal sealed class NestPreview : DisplayConduit
    {
        private Func<bool> _isOnCanvas;
        private List<Polyline> _sheets;
        private List<Polyline> _borders;
        private List<Curve> _result;
        private string _text;

        public void Start(Func<bool> isOnCanvas)
        {
            _isOnCanvas = isOnCanvas;
            Change(null, null, null, null, true);
        }

        // On the UI thread; the caller redraws the views when this returns true.
        public bool Show(List<Polyline> sheets, List<Polyline> borders, string text)
        {
            if (
                Enabled
                && ReferenceEquals(sheets, _sheets)
                && ReferenceEquals(borders, _borders)
                && text == _text
            )
                return false;

            _sheets = sheets;
            _borders = borders;
            _text = text;
            _result = null;

            return Enabled = true;
        }

        public void ShowResult(List<Curve> result) => Change(null, null, null, result, true);

        public void Stop() => Change(null, null, null, null, false);

        // Also called beside the UI thread; does not wait for it.
        private void Change(
            List<Polyline> sheets,
            List<Polyline> borders,
            string text,
            List<Curve> result,
            bool enabled
        ) => RhinoApp.InvokeOnUiThread((Action)(() => Set(sheets, borders, text, result, enabled)));

        private void Set(
            List<Polyline> sheets,
            List<Polyline> borders,
            string text,
            List<Curve> result,
            bool enabled
        )
        {
            if (!enabled && !Enabled)
                return;

            _sheets = sheets;
            _borders = borders;
            _text = text;
            _result = result;
            Enabled = enabled;
            RhinoDoc.ActiveDoc?.Views.Redraw();
        }

        protected override void PostDrawObjects(DrawEventArgs e)
        {
            if (!_isOnCanvas())
            {
                Enabled = false;
                return;
            }

            foreach (Polyline sheet in _sheets ?? new List<Polyline>())
                if (sheet?.Count > 1)
                    e.Display.DrawPolyline(sheet, Color.Gray);

            foreach (Polyline border in _borders ?? new List<Polyline>())
                if (border?.Count > 1)
                    e.Display.DrawPolyline(border, Color.OrangeRed, 2);

            foreach (Curve curve in _result ?? new List<Curve>())
                e.Display.DrawCurve(curve, Color.FromArgb(40, 40, 40));
        }

        protected override void DrawForeground(DrawEventArgs e)
        {
            if (_text != null)
                e.Display.Draw2dText(_text, Color.OrangeRed, new Point2d(20, 40), false, 14);
        }
    }
}
