using System;
using System.Runtime.InteropServices;
using OpenNestCore;

namespace nest_rhino_lib
{
    // How finely a curve is turned into a nesting outline, and how far the curve gets past that
    // outline. The rules live in the C++ core (src/cpp/core/geometry/ring_math.cpp); this passes the curve
    // in as a callback, because only RhinoCommon can evaluate it.
    //
    // Outlines are sampled ON the curve because nobody knows yet whether a ring will be a part
    // outline, a hole, a sheet or a sheet void, and those have to err in opposite directions. Once
    // the role is known, nest_geo.role_allowance measures the escape and offsets the ring by it.
    internal static class curve_sampling
    {
        private static readonly CoreNative.Sampling fine = settings(0);
        private static readonly CoreNative.Sampling coarse = settings(1);

        public static double step_angle_fine
        {
            get { return fine.step_angle; }
        }
        public static double step_angle_coarse
        {
            get { return coarse.step_angle; }
        }
        public static double sagitta_fraction_fine
        {
            get { return fine.sagitta_fraction; }
        }
        public static double sagitta_fraction_coarse
        {
            get { return coarse.sagitta_fraction; }
        }
        public static double chord_fraction_of_ring_fine
        {
            get { return fine.chord_fraction_of_ring; }
        }
        public static double chord_fraction_of_ring_coarse
        {
            get { return coarse.chord_fraction_of_ring; }
        }
        public static int max_divisions_fine
        {
            get { return fine.max_divisions; }
        }
        public static int max_divisions_coarse
        {
            get { return coarse.max_divisions; }
        }
        public static int sagitta_probes
        {
            get { return fine.sagitta_probes; }
        }
        public static int escape_probes_per_chord
        {
            get { return fine.escape_probes_per_chord; }
        }
        public static int escape_seed_intervals
        {
            get { return fine.escape_seed_intervals; }
        }
        public static double allowance_safety
        {
            get { return fine.allowance_safety; }
        }

        // The curve at parameter t.
        public delegate void curve_point(double t, out double x, out double y);

        // The parameters at which the curve is divided into n pieces.
        public delegate double[] curve_divisions(int n);

        private static CoreNative.Sampling settings(int preset)
        {
            CoreNative.Sampling s;
            CoreNative.on_sampling_settings(preset, out s);

            return s;
        }

        public static double sagitta_budget(
            double seg_diag,
            double ring_diag,
            double frac,
            double ring_frac,
            double mtol
        )
        {
            return CoreNative.on_sagitta_budget(seg_diag, ring_diag, frac, ring_frac, mtol);
        }

        public static int divisions_for_turn(double turn_angle, double step_angle, int cap)
        {
            return CoreNative.on_divisions_for_turn(turn_angle, step_angle, cap);
        }

        public static double worst_sagitta(curve_point at, double[] ts, double t_end, int probes)
        {
            if (at == null || ts == null || ts.Length == 0)
                return 0.0;

            Callbacks cb = new Callbacks(at, null);
            double worst = CoreNative.on_worst_sagitta(
                cb.point,
                IntPtr.Zero,
                ts.Length,
                ts,
                t_end,
                probes
            );
            cb.finish();

            return worst;
        }

        public static int divisions_for_sagitta(
            curve_point at,
            curve_divisions div,
            int n0,
            int cap,
            double dev_tol,
            double t_end,
            int probes
        )
        {
            if (cap < 1)
                cap = 1;

            if (at == null || div == null)
                return Math.Min(cap, Math.Max(1, n0));

            Callbacks cb = new Callbacks(at, div);
            int n = CoreNative.on_divisions_for_sagitta(
                cb.point,
                cb.divide,
                IntPtr.Zero,
                n0,
                cap,
                dev_tol,
                t_end,
                probes
            );
            cb.finish();

            return n;
        }

        public static int[] rdp_closed(
            double[] x,
            double[] y,
            int n,
            double eps,
            bool[] locked = null
        )
        {
            if (x == null || y == null)
            {
                int[] all = new int[Math.Max(0, n)];

                for (int i = 0; i < all.Length; i++)
                    all[i] = i;

                return all;
            }

            byte[] lk = null;

            if (locked != null)
            {
                lk = new byte[n];

                for (int i = 0; i < n && i < locked.Length; i++)
                    lk[i] = locked[i] ? (byte)1 : (byte)0;
            }

            double[] xy = CoreNative.Interleave(x, y, n);

            return CoreNative.Buffer<int>(
                n,
                1,
                (max, buf) => CoreNative.on_rdp_ring(n, xy, eps, lk, max, buf)
            );
        }

        public static double dist_to_ring(double[] x, double[] y, int n, double px, double py)
        {
            if (x == null || y == null || n < 2)
                return 0.0;

            double edge;

            return CoreNative.on_ring_distance(n, CoreNative.Interleave(x, y, n), px, py, out edge);
        }

        public static double max_escape_adaptive(
            double[] rx,
            double[] ry,
            int rn,
            curve_point at,
            double[] seeds,
            bool outside,
            int probes_per_chord,
            int budget,
            out int probes
        )
        {
            probes = 0;

            if (rx == null || ry == null || at == null || seeds == null)
                return 0.0;

            if (rn < 3 || rx.Length < rn || ry.Length < rn || seeds.Length < 2)
                return 0.0;

            Callbacks cb = new Callbacks(at, null);
            double worst = CoreNative.on_max_escape(
                rn,
                CoreNative.Interleave(rx, ry, rn),
                cb.point,
                IntPtr.Zero,
                seeds.Length,
                seeds,
                outside ? 1 : 0,
                probes_per_chord,
                budget,
                out probes
            );
            cb.finish();

            return worst;
        }

        // An exception must not travel through native frames: it is held here, the native call is
        // aborted, and finish() throws it again. finish() also keeps the delegates alive until the
        // call has returned.
        private sealed class Callbacks
        {
            public readonly CoreNative.CurvePoint point;
            public readonly CoreNative.CurveDivide divide;
            private Exception error;

            public Callbacks(curve_point at, curve_divisions div)
            {
                point = delegate(IntPtr user, double t, out double x, out double y)
                {
                    try
                    {
                        at(t, out x, out y);
                        return 0;
                    }
                    catch (Exception e)
                    {
                        error = e;
                        x = y = 0.0;

                        return 1;
                    }
                };
                divide = delegate(IntPtr user, int n, IntPtr ts)
                {
                    try
                    {
                        double[] p = div(n);

                        if (p == null)
                            return 0;

                        int count = Math.Min(n, p.Length);
                        Marshal.Copy(p, 0, ts, count);

                        return count;
                    }
                    catch (Exception e)
                    {
                        error = e;
                        return -1;
                    }
                };
            }

            public void finish()
            {
                GC.KeepAlive(this);

                if (error != null)
                    throw new InvalidOperationException("curve evaluation failed", error);
            }
        }
    }
}
