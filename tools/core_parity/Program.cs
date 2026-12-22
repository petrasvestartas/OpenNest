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
            SimplifyChecks.Run();
            JobChecks.Run();
            return Check.Report();
        }
    }
}
