namespace core_parity
{
    static class Program
    {
        static int Main()
        {
            RingChecks.Run();
            return Check.Report();
        }
    }
}
