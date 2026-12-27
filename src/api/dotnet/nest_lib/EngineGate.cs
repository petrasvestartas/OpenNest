using System;
using System.Collections.Generic;

namespace opennest_2
{
    /// <summary>
    /// Each engine makes one solve at a time in a process. A solve takes the gate of its engine;
    /// others wait in order and are woken when it is free. Different engines do not block each
    /// other.
    /// </summary>
    public sealed class EngineGate
    {
        public static readonly EngineGate Nfp = new EngineGate();
        public static readonly EngineGate Physics = new EngineGate();
        public static readonly EngineGate Constructive = new EngineGate();

        private readonly object _gate = new object();
        private bool _busy = false;
        private readonly List<Action> _waiters = new List<Action>();

        /// <summary>
        /// Takes the gate and returns true, or puts <paramref name="wake"/> in the queue and
        /// returns false. Pass the same delegate every time (keep it in a field): the queue
        /// compares by reference.
        /// </summary>
        public bool TryAcquire(Action wake)
        {
            lock (_gate)
            {
                if (_busy)
                {
                    if (wake != null && !_waiters.Contains(wake))
                        _waiters.Add(wake);

                    return false;
                }

                _busy = true;

                if (wake != null)
                    _waiters.Remove(wake);

                return true;
            }
        }

        /// <summary>Waits for the gate, for a caller that needs its result within the call. False:
        /// still busy after that time.</summary>
        public bool Wait(int seconds)
        {
            DateTime end = DateTime.UtcNow.AddSeconds(seconds);

            lock (_gate)
            {
                while (_busy)
                {
                    TimeSpan left = end - DateTime.UtcNow;

                    if (left <= TimeSpan.Zero)
                        return false;

                    System.Threading.Monitor.Wait(_gate, left);
                }

                return _busy = true;
            }
        }

        /// <summary>How long such a caller waits, in seconds.</summary>
        internal const int PATIENCE = 60;

        /// <summary>Free the gate and wake the next queued component (if any).</summary>
        public void Release()
        {
            Action next = null;

            lock (_gate)
            {
                _busy = false;
                System.Threading.Monitor.PulseAll(_gate);

                if (_waiters.Count > 0)
                    next = _waiters[0];
            } // peek; it removes itself on acquire

            next?.Invoke();
        }

        /// <summary>Drop a component out of the queue (e.g. when it is Stopped or
        /// removed).</summary>
        public void Dequeue(Action wake)
        {
            lock (_gate)
            {
                _waiters.Remove(wake);
            }
        }
    }
}
