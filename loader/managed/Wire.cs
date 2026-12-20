using System;
using System.IO;
using System.IO.Pipes;
using System.Text;

namespace Llt
{
    /// <summary>
    /// RX-13: the tap's side of WIRE.md section 7. `tapdriver.exe` owns the pipe and reads it; this class connects, and
    /// reports honestly when there is nobody to connect to, because that is when the poller writes its capture file.
    ///
    /// Writes happen on the Unity main thread (the poll runs there), so a connect that waited would be a frame. `Connect(0)`
    /// asks "is a receiver listening right now" and gives up, and the ask itself is rate-limited to once every two seconds.
    /// </summary>
    internal sealed class Wire
    {
        private const string PipeName = "llt-game-tap";
        private const int RetryMilliseconds = 2000;

        private readonly object _sync = new object();
        private NamedPipeClientStream _pipe;
        private StreamWriter _writer;
        private int _nextAttempt;

        /// <summary>
        /// One line onto the pipe. False means "no receiver": the caller writes the line to its capture file instead.
        /// </summary>
        public bool TryWrite(string line)
        {
            lock (_sync)
            {
                if (_writer == null && !Connect()) { return false; }

                try
                {
                    _writer.WriteLine(line);
                    return true;
                }
                catch (Exception e)
                {
                    Bootstrap.Log("wire: write failed (" + e.Message + "); falling back to the capture file");
                    Drop();
                    return false;
                }
            }
        }

        private bool Connect()
        {
            int now = Environment.TickCount;
            // Unchecked on purpose: TickCount wraps every ~49 days, and the difference is what stays meaningful.
            if (unchecked(now - _nextAttempt) < 0) { return false; }
            _nextAttempt = unchecked(now + RetryMilliseconds);

            NamedPipeClientStream pipe = null;
            try
            {
                pipe = new NamedPipeClientStream(".", PipeName, PipeDirection.Out);
                pipe.Connect(0);
                _pipe = pipe;
                _writer = new StreamWriter(pipe, new UTF8Encoding(false)) { AutoFlush = true };
                Bootstrap.Log("wire: connected to \\\\.\\pipe\\" + PipeName);
                return true;
            }
            catch (Exception)
            {
                // No receiver yet, which is not an error: the game runs without the driver, and the file still records it.
                if (pipe != null) { try { pipe.Dispose(); } catch { } }
                return false;
            }
        }

        public void Close()
        {
            lock (_sync) { Drop(); }
        }

        private void Drop()
        {
            try { if (_writer != null) { _writer.Dispose(); } } catch { }
            _writer = null;
            if (_pipe != null)
            {
                try { _pipe.Dispose(); } catch { }
                _pipe = null;
            }
        }
    }
}
