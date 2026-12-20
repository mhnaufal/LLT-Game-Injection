using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Text;
using System.Threading;
using UnityEngine;

namespace Llt.TextTap
{
    /// <summary>
    /// Reads the text of a component and hands one JSON line per change to the writer thread.
    /// The reader is a cached reflective read of the `text` property — every hook we install ends up here, which is
    /// why one reader covers set_text, SetText(...) and OnEnable alike (Rx-1 §2).
    /// </summary>
    internal static class Tap
    {
        private const int MaxText = 4000;
        private const int MaxInstances = 20000;
        private const int DrainMilliseconds = 3000;

        private static readonly BlockingCollection<string> Queue =
            new BlockingCollection<string>(new ConcurrentQueue<string>(), 16384);

        private static readonly Dictionary<Type, PropertyInfo> TextProperties = new Dictionary<Type, PropertyInfo>();
        private static readonly Dictionary<int, string> LastByInstance = new Dictionary<int, string>();
        private static readonly object Sync = new object();

        internal static long Emitted;
        internal static long Dropped;
        internal static long Errors;

        internal static string MirrorPath { get; private set; }

        private static Thread _writer;

        internal static void Start()
        {
            MirrorPath = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "llt-tap.jsonl");

            // One run, one file. Appending across runs silently glued two sessions together and made a per-run
            // comparison meaningless, so the previous run is rotated out of the way instead.
            try
            {
                if (File.Exists(MirrorPath))
                {
                    var previous = Path.Combine(
                        Path.GetDirectoryName(MirrorPath), "llt-tap.previous.jsonl");
                    File.Copy(MirrorPath, previous, true);
                    File.Delete(MirrorPath);
                }
            }
            catch { }

            _writer = new Thread(WriteLoop)
            {
                IsBackground = true,
                Name = "llt-tap-writer"
            };
            _writer.Start();
        }

        /// <summary>
        /// Complete the queue and give the writer a moment to drain it. Without the join the tail of a run is lost:
        /// OnDestroy is the last thing to run, and the process kills a background thread the instant it returns.
        /// </summary>
        internal static void Stop()
        {
            Queue.CompleteAdding();
            var writer = _writer;
            if (writer != null && writer.IsAlive) { writer.Join(DrainMilliseconds); }
        }

        internal static void Emit(Component component, string hook)
        {
            if (component == null) { return; }

            string line;
            try
            {
                var type = component.GetType();
                var text = ReadText(type, component);
                if (string.IsNullOrEmpty(text)) { return; }
                if (text.Length > MaxText) { text = text.Substring(0, MaxText); }

                // One emit per distinct text per component: the same value reaching two of our hooks (or the history
                // panel re-setting a line) must not double-count. The receiver dedupes across components.
                int id = component.GetInstanceID();
                lock (Sync)
                {
                    string last;
                    if (LastByInstance.TryGetValue(id, out last) && last == text) { return; }
                    if (LastByInstance.Count > MaxInstances) { LastByInstance.Clear(); }
                    LastByInstance[id] = text;
                }

                line = BuildLine(hook, type.FullName, PathOf(component), text);
            }
            catch (Exception e)
            {
                Interlocked.Increment(ref Errors);
                if (Errors <= 5) { TextTapPlugin.Log.LogWarning("[llt-tap] emit failed: " + e.Message); }
                return;
            }

            if (Queue.IsAddingCompleted || !Queue.TryAdd(line)) { Interlocked.Increment(ref Dropped); }
            else { Interlocked.Increment(ref Emitted); }

            // A writer that stops consuming is otherwise invisible until the run ends: the queue just grows. Say so.
            if (Queue.Count > 1000 && DateTime.UtcNow >= _nextBacklogWarning)
            {
                _nextBacklogWarning = DateTime.UtcNow.AddSeconds(5);
                TextTapPlugin.Log.LogWarning("[llt-tap] writer is behind: " + Queue.Count + " line(s) queued, "
                    + Interlocked.Read(ref Emitted) + " emitted");
            }
        }

        private static DateTime _nextBacklogWarning = DateTime.MinValue;

        private static string ReadText(Type type, Component component)
        {
            PropertyInfo property;
            lock (Sync)
            {
                if (!TextProperties.TryGetValue(type, out property))
                {
                    property = type.GetProperty("text", BindingFlags.Public | BindingFlags.Instance);
                    TextProperties[type] = property;
                }
            }
            if (property == null) { return null; }
            return property.GetValue(component, null) as string;
        }

        internal static string PathOf(Component component)
        {
            var names = new Stack<string>(8);
            for (var transform = component.transform; transform != null; transform = transform.parent)
            {
                names.Push(transform.name);
            }

            var path = new StringBuilder(64);
            while (names.Count > 0)
            {
                path.Append('/').Append(names.Pop());
            }
            return path.ToString();
        }

        private static string BuildLine(string hook, string type, string path, string text)
        {
            var line = new StringBuilder(text.Length + 128);
            line.Append("{\"t\":").Append(DateTimeOffset.UtcNow.ToUnixTimeMilliseconds())
                .Append(",\"hook\":");
            Escape(line, hook);
            line.Append(",\"type\":");
            Escape(line, type);
            line.Append(",\"path\":");
            Escape(line, path);
            line.Append(",\"text\":");
            Escape(line, text);
            line.Append('}');
            return line.ToString();
        }

        internal static void AppendJson(StringBuilder target, string value)
        {
            Escape(target, value);
        }

        private static void Escape(StringBuilder target, string value)
        {
            target.Append('"');
            if (value != null)
            {
                for (int i = 0; i < value.Length; i++)
                {
                    char c = value[i];
                    switch (c)
                    {
                        case '"': target.Append("\\\""); break;
                        case '\\': target.Append("\\\\"); break;
                        case '\n': target.Append("\\n"); break;
                        case '\r': target.Append("\\r"); break;
                        case '\t': target.Append("\\t"); break;
                        default:
                            if (c < 0x20) { target.Append("\\u").Append(((int)c).ToString("x4")); }
                            else { target.Append(c); }
                            break;
                    }
                }
            }
            target.Append('"');
        }

        /// <summary>
        /// Opens the mirror for append. Called again after any failure, and the caller drops the writer rather than
        /// giving up: a recorder that stops writing for the rest of a run loses everything after the failure.
        /// </summary>
        private static StreamWriter OpenMirror()
        {
            try
            {
                return new StreamWriter(
                    new FileStream(MirrorPath, FileMode.Append, FileAccess.Write, FileShare.ReadWrite),
                    new UTF8Encoding(false))
                { AutoFlush = true };
            }
            catch (Exception e)
            {
                WriteFailures++;
                if (WriteFailures <= 3)
                {
                    TextTapPlugin.Log.LogWarning("[llt-tap] cannot append to " + MirrorPath + ": " + e.Message);
                }
                return null;
            }
        }

        internal static long WriteFailures;

        /// <summary>
        /// The file is the only sink on purpose. RX-2 run 1 and 2 both lost the run to a socket: a TcpClient connect
        /// that never returned sat on this thread's critical path, the queue swallowed 1800 lines, and only the first
        /// splash-screen burst reached disk (measured 2026-11-02: 1884 emitted, 78 written). Raw appends cost
        /// 0.09 ms/line here, so there is nothing to gain from a network hop inside the game process.
        /// tap-endpoint.ps1 tails this file instead.
        /// </summary>
        private static void WriteLoop()
        {
            StreamWriter mirror = null;
            long written = 0;
            long lastBeat = 0;

            try
            {
                foreach (var line in Queue.GetConsumingEnumerable())
                {
                    try
                    {
                        if (mirror == null) { mirror = OpenMirror(); }
                        if (mirror != null)
                        {
                            try { mirror.WriteLine(line); written++; }
                            catch (Exception e)
                            {
                                WriteFailures++;
                                if (WriteFailures <= 3) { TextTapPlugin.Log.LogWarning("[llt-tap] write failed: " + e.Message); }
                                try { mirror.Dispose(); } catch { }
                                mirror = null;
                            }
                        }

                        if (written > 0 && written % 500 == 0 && written != lastBeat)
                        {
                            lastBeat = written;
                            TextTapPlugin.Log.LogInfo("[llt-tap] " + written + " line(s) written to the mirror");
                        }
                    }
                    catch (Exception e)
                    {
                        WriteFailures++;
                        if (WriteFailures <= 3) { TextTapPlugin.Log.LogWarning("[llt-tap] writer line failed: " + e.Message); }
                    }
                }
            }
            catch (Exception e)
            {
                TextTapPlugin.Log.LogError("[llt-tap] writer loop died: " + e);
            }
            finally
            {
                try { if (mirror != null) { mirror.Flush(); mirror.Dispose(); } } catch { }
                TextTapPlugin.Log.LogInfo("[llt-tap] writer stopped after " + written + " line(s), " + WriteFailures + " write failure(s)");
            }
        }
    }
}
