namespace core_parity
{
    static class Program
    {
        static int Main()
        {
            RingChecks.Run();
            LayoutChecks.Run();
            BoxChecks.Run();
            PackingChecks.Run();
            return Check.Report();
        }
    }
}
