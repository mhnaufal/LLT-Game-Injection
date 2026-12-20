using System;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Text;
using UnityEngine;

namespace Llt
{
    /// <summary>
    /// Polls every text component Unity is showing ten times a second and writes the ones that changed.
    ///
    /// Why polling and not setters: patching eleven TMP/UGUI setter methods needs Harmony or a native detour, which is
    /// the dependency RX-5 exists to remove. A poll sees exactly what the components hold, catches SetText/SetCharArray
    /// without knowing they exist, and 10 Hz is faster than a dialogue line changes. What it cannot see is a line that
    /// appears and is replaced inside 100 ms, which for a subtitle panel does not happen.
    /// </summary>
    public class TextPoller : MonoBehaviour
    {
        private const float Interval = 0.1f;
        private const int MaxText = 4000;

        private static readonly string[] TextTypeNames =
        {
            "TMPro.TMP_Text",
            "UnityEngine.UI.Text",
            "UnityEngine.UIElements.TextElement"
        };

        private readonly Dictionary<int, string> _last = new Dictionary<int, string>();
        private readonly Dictionary<Type, PropertyInfo> _textProperty = new Dictionary<Type, PropertyInfo>();
        private List<Type> _types;
        private StreamWriter _writer;
        private Wire _wire;
        private float _next;
        private long _written;
        private long _seq;
        private long _tick;

        private void Start()
        {
            try
            {
                _writer = new StreamWriter(
                    new FileStream(Bootstrap.OutputPath, FileMode.Append, FileAccess.Write, FileShare.ReadWrite),
                    new UTF8Encoding(false))
                { AutoFlush = true };
            }
            catch (Exception e) { Bootstrap.Log("cannot write " + Bootstrap.OutputPath + ": " + e.Message); }

            // RX-13: the pipe is the live sink. The file above stays open as the fallback, and it stays empty while a
            // receiver is listening -- one session, one sink.
            _wire = new Wire();

            _types = new List<Type>();
            foreach (string name in TextTypeNames)
            {
                var type = FindType(name);
                if (type != null) { _types.Add(type); }
                Bootstrap.Log(type == null ? "type not loaded: " + name : "polling " + type.FullName);
            }
        }

        private void Update()
        {
            float now = Time.realtimeSinceStartup;
            if (now < _next) { return; }
            _next = now + Interval;

            // One tick per poll pass. WIRE.md §1 defines a tick as "every event with the same tick was observed at the
            // same instant", and a pass is the only instant this tap has: the setter hooks get that for free, a poll has
            // to stamp it.
            _tick++;
            foreach (var type in _types) { Poll(type); }
        }

        private void Poll(Type type)
        {
            UnityEngine.Object[] objects;
            try { objects = UnityEngine.Object.FindObjectsOfType(type); }
            catch (Exception e) { Bootstrap.Log("FindObjectsOfType failed: " + e.Message); return; }

            for (int i = 0; i < objects.Length; i++)
            {
                var component = objects[i] as Component;
                if (component == null) { continue; }

                string text;
                try { text = ReadText(component); }
                catch { continue; }
                if (string.IsNullOrEmpty(text)) { continue; }
                if (text.Length > MaxText) { text = text.Substring(0, MaxText); }

                int id = component.GetInstanceID();
                string previous;
                if (_last.TryGetValue(id, out previous) && previous == text) { continue; }
                _last[id] = text;

                Write(component, text);
            }
        }

        private string ReadText(Component component)
        {
            var type = component.GetType();
            PropertyInfo property;
            if (!_textProperty.TryGetValue(type, out property))
            {
                property = type.GetProperty("text", BindingFlags.Public | BindingFlags.Instance);
                _textProperty[type] = property;
            }
            if (property == null) { return null; }
            return property.GetValue(component, null) as string;
        }

        /// <summary>
        /// Writes one `WIRE.md` §1 raw tuple. The earlier shape (`t/hook/type/path/text`) was the tap's own format, and
        /// `core/` cannot read it: the transcript cannot be scored until every engine speaks the same contract. The old
        /// fields are not kept alongside, because a second schema in one file is exactly what the contract forbids.
        /// </summary>
        private void Write(Component component, string text)
        {
            if (_writer == null && _wire == null) { return; }

            string path = PathOf(component);
            int split = path.LastIndexOf('/');
            string panel = split > 0 ? path.Substring(0, split) : "/";
            string widget = split >= 0 ? path.Substring(split + 1) : path;

            var line = new StringBuilder(text.Length + 160);
            line.Append("{\"v\":1,\"kind\":\"raw\",\"seq\":").Append(++_seq);
            line.Append(",\"tick\":").Append(_tick);
            line.Append(",\"t\":").Append(DateTimeOffset.UtcNow.ToUnixTimeMilliseconds());
            line.Append(",\"engine\":\"unity.mono\"");
            line.Append(",\"panel\":");
            Escape(line, panel);
            line.Append(",\"widget\":");
            Escape(line, widget);
            line.Append(",\"text\":");
            Escape(line, text);
            line.Append('}');

            try
            {
                // WIRE.md section 7: the pipe wins when a receiver is listening; the file is the session with no driver.
                if (_wire != null && _wire.TryWrite(line.ToString()))
                {
                    _written++;
                }
                else
                {
                    _writer.WriteLine(line.ToString());
                    _written++;
                }
                if (_written % 500 == 0) { Bootstrap.Log(_written + " line(s) written"); }
            }
            catch (Exception e) { Bootstrap.Log("write failed: " + e.Message); }
        }

        private static string PathOf(Component component)
        {
            var names = new Stack<string>(8);
            for (var transform = component.transform; transform != null; transform = transform.parent)
            {
                names.Push(transform.name);
            }

            var path = new StringBuilder(64);
            while (names.Count > 0) { path.Append('/').Append(names.Pop()); }
            return path.ToString();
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

        private static Type FindType(string fullName)
        {
            foreach (var assembly in AppDomain.CurrentDomain.GetAssemblies())
            {
                try
                {
                    var type = assembly.GetType(fullName, false);
                    if (type != null) { return type; }
                }
                catch { }
            }
            return null;
        }

        private void OnDestroy()
        {
            Bootstrap.Log("poller destroyed after " + _written + " line(s)");
            try { if (_wire != null) { _wire.Close(); } } catch { }
            try { if (_writer != null) { _writer.Flush(); _writer.Dispose(); } } catch { }
        }
    }
}
