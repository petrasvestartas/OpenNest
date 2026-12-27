using System;

namespace System.Windows.Forms
{
    [Flags]
    public enum Keys
    {
        None,
        Escape = 27,
    }

    [Flags]
    public enum MouseButtons
    {
        None,
    }

    public enum DialogResult
    {
        None,
        OK,
    }

    public enum MessageBoxButtons
    {
        OK,
    }

    public enum MessageBoxIcon
    {
        None,
        Error = 16,
    }

    public interface IWin32Window
    {
        IntPtr Handle { get; }
    }

    public class Control : IWin32Window
    {
        public IntPtr Handle => IntPtr.Zero;
    }

    public class Form : Control
    {
        public static int Shown; // a user would have to close these

        public DialogResult ShowDialog() => ShowDialog(null);

        public DialogResult ShowDialog(IWin32Window owner)
        {
            Shown++;
            return DialogResult.OK;
        }
    }

    public class CheckBox : Control
    {
        public bool Checked { get; set; }
    }

    public class ToolStripDropDown : Control { }

    public class ToolStripItem : Control { }

    public class ToolStripMenuItem : ToolStripItem { }

    public class Cursor { }

    public class Application
    {
        public static void DoEvents() { }
    }

    public class MessageBox
    {
        public static DialogResult Show(string text) => Show(null, text, null, 0, 0);

        public static DialogResult Show(string text, string title) => Show(null, text, title, 0, 0);

        public static DialogResult Show(
            string text,
            string title,
            MessageBoxButtons buttons,
            MessageBoxIcon icon
        ) => Show(null, text, title, buttons, icon);

        public static DialogResult Show(
            IWin32Window owner,
            string text,
            string title,
            MessageBoxButtons buttons,
            MessageBoxIcon icon
        )
        {
            Console.WriteLine("message box: " + text);
            return DialogResult.OK;
        }
    }
}
