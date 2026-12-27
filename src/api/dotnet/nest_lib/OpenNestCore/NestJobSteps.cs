using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;

namespace OpenNestCore
{
    // The steps of a nest one by one, for callers of versions before 2.112. Solve does all of them.
    public sealed partial class NestJob
    {
        public CoreNative.Flat Flatten(int batch)
        {
            CoreNative.Flat flat;
            Require(CoreNative.on_nest_flatten(handle, batch, out flat));

            return flat;
        }

        // After SetResult of a batch of OpenNestCollision or OpenNestConstructive: when copies are
        // left out, or more sheets are used than the area of the parts asks for, OpenNest2 nests
        // the batch (on_nest_exact_fit); its result is taken only with more copies placed or fewer
        // sheets. rotations: the steps of the solver that ran; of these the quarter or half turns
        // are used, so no part gets an angle it may not have.
        // seconds: the most it may take; Stop() ends it at once.
        // inputOrder: 0 off, 1 loose, 2 strict, as the solver that ran had it; the search keeps it.
        public bool ExactFit(
            int batch,
            int rotations,
            int seed,
            bool useHoles,
            double seconds,
            int inputOrder
        )
        {
            CoreNative.NfpSettings settings;
            CoreNative.on_exact_fit_settings(
                rotations,
                seed,
                useHoles ? 1 : 0,
                inputOrder,
                out settings
            );

            return Require(CoreNative.on_nest_exact_fit(handle, batch, ref settings, seconds)) == 1;
        }

        public void SetResult(
            int batch,
            double[] tx,
            double[] ty,
            double[] angle,
            int[] sheet,
            int sheets_used
        )
        {
            Require(
                CoreNative.on_nest_set_result(handle, batch, tx, ty, angle, sheet, sheets_used)
            );
        }

        // Placed copies among a collision engine output.
        public List<PlacedCopy> Place(
            int batch,
            double[] tx,
            double[] ty,
            double[] angle,
            int[] sheet
        )
        {
            return Placed(
                sheet.Length,
                (int max, int[] group, CoreNative.Placement[] at) =>
                    CoreNative.on_nest_place(handle, batch, tx, ty, angle, sheet, max, group, at)
            );
        }

        // Puts loose parts where they touch most, after Assemble. The outlines of the job are those
        // the solver nested, so a distance between parts is already in them. rotations: steps of
        // parts without their own number, 0 = any angle.
        public int Tidy(int rotations)
        {
            return TidyWith(rotations, 0);
        }

        // The same, and at its end free places are filled as inputOrder (0 off, 1 loose, 2 strict)
        // allows it; Result and ResultSheets change with it, and parts left out may have found a
        // place.
        public int Tidy(int rotations, int inputOrder, bool freeSheets)
        {
            return TidyWith(rotations, CoreNative.TidySettings.Fill(inputOrder, freeSheets));
        }

        private int TidyWith(int rotations, int reserved)
        {
            CoreNative.TidySettings settings = new CoreNative.TidySettings
            {
                struct_size = Marshal.SizeOf(typeof(CoreNative.TidySettings)),
                pairs = 1,
                reserved = reserved,
            };
            return Require(CoreNative.on_nest_tidy(handle, ref settings, rotations, IntPtr.Zero));
        }

        // The arrays for the part-by-part solver: the next run of equal sheets and the copies that
        // are left. copy_count is 0 when nothing is left. Its result goes to SetRun.
        public CoreNative.ConstructiveBatch NextRun(
            int batch,
            CoreNative.ConstructiveSettings settings
        )
        {
            CoreNative.ConstructiveBatch arrays;
            Require(CoreNative.on_nest_constructive_run(handle, batch, ref settings, out arrays));

            return arrays;
        }

        // Placed copies among an output of the part-by-part solver, with those of the runs before.
        // count: copies of the batch.
        public List<PlacedCopy> Place(
            int batch,
            NestConstructive.Native.Placement[] output,
            int count
        )
        {
            double[] tx;
            double[] ty;
            double[] angle;
            int[] sheet;
            int[] mirrored;
            Columns(output, out tx, out ty, out angle, out sheet, out mirrored);

            return Placed(
                count,
                (int max, int[] group, CoreNative.Placement[] at) =>
                    CoreNative.on_nest_place_mirrored(
                        handle,
                        batch,
                        tx,
                        ty,
                        angle,
                        sheet,
                        mirrored,
                        max,
                        group,
                        at
                    )
            );
        }

        public void SetRun(int batch, NestConstructive.Native.Placement[] output)
        {
            double[] tx;
            double[] ty;
            double[] angle;
            int[] sheet;
            int[] mirrored;
            Columns(output, out tx, out ty, out angle, out sheet, out mirrored);
            Require(CoreNative.on_nest_set_run(handle, batch, tx, ty, angle, sheet, mirrored));
        }

        private static void Columns(
            NestConstructive.Native.Placement[] output,
            out double[] tx,
            out double[] ty,
            out double[] angle,
            out int[] sheet,
            out int[] mirrored
        )
        {
            tx = Array.ConvertAll(output, p => p.tx);
            ty = Array.ConvertAll(output, p => p.ty);
            angle = Array.ConvertAll(output, p => p.angle);
            sheet = Array.ConvertAll(output, p => p.sheet);
            mirrored = Array.ConvertAll(output, p => p.mirrored);
        }
    }
}
