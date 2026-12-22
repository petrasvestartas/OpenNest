namespace core_parity
{
    static class Program
    {
        static int Main()
        {
            RingChecks.Run();
            LayoutChecks.Run();
            return Check.Report();
        }
    }
}
