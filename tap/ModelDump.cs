using System;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Text;
using UnityEngine;

namespace Llt.TextTap
{
    /// <summary>
    /// RX-3b: the game's own dialogue view is the ground truth, so ask it instead of guessing from paths.
    ///
    /// Every two seconds, while a Rogue Trader dialogue panel exists, this writes one JSON line holding the panel's
    /// instance fields (that is where the game keeps the cue text, the speaker and the answers) and every text component
    /// underneath it. Comparing that against what the tap captured answers the two questions a path filter cannot:
    /// which real lines did the filter miss, and which of its lines the game never displays.
    ///
    /// It is read-only: reflection reads fields and `text`, nothing is assigned, and the game is never called.
    /// </summary>
    internal static class ModelDump
    {
        private const string ViewTypeName = "SurfaceDialogPCView";
        private static readonly TimeSpan Every = TimeSpan.FromSeconds(2);

        private static Type _viewType;
        private static Type _tmpTextType;
        private static MethodInfo _findObjectsOfType;
        private static FieldInfo[] _fields;
        private static string _lastSignature;
        private static DateTime _nextAttempt = DateTime.MinValue;

        internal static string DumpPath { get; private set; }
        internal static long Dumps { get; private set; }
        internal static long Failures { get; private set; }

        internal static void Initialize()
        {
            DumpPath = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "llt-tap-model.jsonl");
            try { if (File.Exists(DumpPath)) { File.Delete(DumpPath); } } catch { }
            _findObjectsOfType = typeof(UnityEngine.Object).GetMethod(
                "FindObjectsOfType", BindingFlags.Public | BindingFlags.Static, null, new[] { typeof(Type) }, null);
            if (_findObjectsOfType == null)
            {
                TextTapPlugin.Log.LogWarning("[llt-tap] model dump unavailable: UnityEngine.Object.FindObjectsOfType(Type) not found");
            }
        }

        /// <summary>Called from the plugin's Update, on the main thread, because Unity objects are not thread safe.</summary>
        internal static void Tick()
        {
            if (_findObjectsOfType == null) { return; }
            if (DateTime.UtcNow < _nextAttempt) { return; }
            _nextAttempt = DateTime.UtcNow + Every;

            try
            {
                if (_viewType == null)
                {
                    _viewType = FindType(ViewTypeName);
                    if (_viewType == null) { return; }
                    TextTapPlugin.Log.LogInfo("[llt-tap] model dump watching " + _viewType.FullName);
                }

                var objects = _findObjectsOfType.Invoke(null, new object[] { _viewType }) as UnityEngine.Object[];
                if (objects == null || objects.Length == 0) { return; }

                foreach (var instance in objects)
                {
                    var component = instance as Component;
                    if (component == null) { continue; }
                    Dump(component);
                }
            }
            catch (Exception e)
            {
                Failures++;
                if (Failures <= 3) { TextTapPlugin.Log.LogWarning("[llt-tap] model dump failed: " + e.Message); }
            }
        }

        private static void Dump(Component view)
        {
            if (_fields == null) { _fields = CollectFields(_viewType); }

            var payload = new StringBuilder(512);
            var fieldPart = new StringBuilder();
            foreach (var field in _fields)
            {
                string rendered = Render(field, view);
                if (rendered == null) { continue; }
                if (fieldPart.Length > 0) { fieldPart.Append(','); }
                TextTap.Tap.AppendJson(fieldPart, field.Name);
                fieldPart.Append(':');
                TextTap.Tap.AppendJson(fieldPart, rendered);
            }

            var textPart = new StringBuilder();
            foreach (var text in TextsUnder(view))
            {
                if (textPart.Length > 0) { textPart.Append(','); }
                TextTap.Tap.AppendJson(textPart, text);
            }

            string signature = fieldPart.ToString() + "|" + textPart.ToString();
            if (signature == _lastSignature) { return; }
            _lastSignature = signature;

            payload.Append("{\"t\":").Append(DateTimeOffset.UtcNow.ToUnixTimeMilliseconds());
            payload.Append(",\"kind\":\"model\",\"type\":");
            TextTap.Tap.AppendJson(payload, _viewType.FullName);
            payload.Append(",\"fields\":{").Append(fieldPart).Append('}');
            payload.Append(",\"texts\":[").Append(textPart).Append("]}");

            try
            {
                File.AppendAllText(DumpPath, payload + Environment.NewLine, new UTF8Encoding(false));
                Dumps++;
            }
            catch (Exception e)
            {
                Failures++;
                if (Failures <= 3) { TextTapPlugin.Log.LogWarning("[llt-tap] model dump write failed: " + e.Message); }
            }
        }

        /// <summary>Strings, enums and primitives only — a reference dump would be noise, its type name is not.</summary>
        private static FieldInfo[] CollectFields(Type type)
        {
            var found = new List<FieldInfo>();
            for (var current = type; current != null && current != typeof(MonoBehaviour); current = current.BaseType)
            {
                foreach (var field in current.GetFields(BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly))
                {
                    found.Add(field);
                }
            }
            return found.ToArray();
        }

        private static string Render(FieldInfo field, object instance)
        {
            try
            {
                if (field.FieldType != typeof(string) && !field.FieldType.IsEnum && !field.FieldType.IsPrimitive)
                {
                    return null;
                }
                var value = field.GetValue(instance);
                if (value == null) { return null; }
                string text = value.ToString();
                if (string.IsNullOrEmpty(text) || text == "0" || text == "False") { return null; }
                return text;
            }
            catch { return null; }
        }

        private static IEnumerable<string> TextsUnder(Component view)
        {
            if (_tmpTextType == null) { _tmpTextType = FindType("TMPro.TMP_Text"); }
            if (_tmpTextType == null) { yield break; }

            var all = view.GetComponentsInChildren(_tmpTextType, true);
            if (all == null) { yield break; }

            foreach (var candidate in all)
            {
                var component = candidate as Component;
                if (component == null) { continue; }
                string text = null;
                try
                {
                    var property = component.GetType().GetProperty("text", BindingFlags.Public | BindingFlags.Instance);
                    if (property != null) { text = property.GetValue(component, null) as string; }
                }
                catch { }
                if (string.IsNullOrEmpty(text)) { continue; }
                yield return (Tap.PathOf(component) ?? "") + " => " + text;
            }
        }

        private static Type FindType(string fullName)
        {
            foreach (var assembly in AppDomain.CurrentDomain.GetAssemblies())
            {
                try
                {
                    foreach (var type in assembly.GetTypes())
                    {
                        if (type.FullName == fullName || type.Name == fullName) { return type; }
                    }
                }
                catch { }
            }
            return null;
        }
    }
}
