using System;
using System.Collections.Generic;
using System.Reflection;
using System.Text;
using HarmonyLib;
using UnityEngine;

namespace Llt.TextTap
{
    /// <summary>
    /// The capture set RX-1 listed, corrected by measurement: a Debug-level run in Rogue Trader bound 11 hooks, and
    /// TMP's SetText and SetCharArray have three and two overloads — reading only set_text would silently miss a game
    /// that writes through them. Resolved by name against whatever the game loaded, exactly the way XUnity's
    /// Prepare/TargetMethod pair does: a missing type or overload costs that one hook, never the plugin.
    /// </summary>
    internal static class Patches
    {
        private const string UguiText = "ugui.text";
        private const string UguiOnEnable = "ugui.onenable";
        private const string UiElementsText = "uielements.text";
        private const string TmpText = "tmp.text";
        private const string TmpSetTextSb = "tmp.settext.sb";
        private const string TmpSetText = "tmp.settext";
        private const string TmpSetTextXyz = "tmp.settext.xyz";
        private const string TmpCharArray = "tmp.chars";
        private const string TmpCharArrayRange = "tmp.chars.range";
        private const string TmpUguiText = "tmpugui.text";
        private const string TmpMeshText = "tmpmesh.text";
        private const string TmpUguiOnEnable = "tmpugui.onenable";
        private const string TmpMeshOnEnable = "tmpmesh.onenable";

        private static readonly string[] Labels =
        {
            UguiText, UguiOnEnable, UiElementsText,
            TmpText, TmpSetTextSb, TmpSetText, TmpSetTextXyz, TmpCharArray, TmpCharArrayRange,
            TmpUguiText, TmpMeshText, TmpUguiOnEnable, TmpMeshOnEnable
        };

        private static readonly HashSet<string> Bound = new HashSet<string>();
        private static readonly HashSet<MethodBase> Patched = new HashSet<MethodBase>();
        private static Harmony _harmony;

        internal static bool AllBound { get { return Bound.Count >= Labels.Length; } }

        internal static string BoundList
        {
            get
            {
                var text = new List<string>();
                foreach (var label in Labels) { text.Add(Bound.Contains(label) ? label : label + "(pending)"); }
                return string.Join(", ", text.ToArray());
            }
        }

        internal static int Install()
        {
            if (_harmony == null) { _harmony = new Harmony(TextTapPlugin.PluginGuid); }

            int before = Bound.Count;

            var uguiText = FindType("UnityEngine.UI.Text");
            var uiElements = FindType("UnityEngine.UIElements.TextElement");
            var tmpText = FindType("TMPro.TMP_Text");
            var tmpUgui = FindType("TMPro.TextMeshProUGUI");
            var tmpMesh = FindType("TMPro.TextMeshPro");

            PatchProperty(uguiText, UguiText, "Post_UguiText");
            PatchMethod(uguiText, UguiOnEnable, "OnEnable", null, "Post_UguiOnEnable");
            PatchProperty(uiElements, UiElementsText, "Post_UiElementsText");

            PatchProperty(tmpText, TmpText, "Post_TmpText");
            PatchMethod(tmpText, TmpSetTextSb, "SetText", new[] { typeof(StringBuilder) }, "Post_TmpSetTextSb");
            PatchMethod(tmpText, TmpSetText, "SetText", new[] { typeof(string), typeof(bool) }, "Post_TmpSetText");
            PatchMethod(tmpText, TmpSetTextXyz, "SetText", new[] { typeof(string), typeof(float), typeof(float), typeof(float) }, "Post_TmpSetTextXyz");
            PatchMethod(tmpText, TmpCharArray, "SetCharArray", new[] { typeof(char[]) }, "Post_TmpCharArray");
            PatchMethod(tmpText, TmpCharArrayRange, "SetCharArray", new[] { typeof(char[]), typeof(int), typeof(int) }, "Post_TmpCharArrayRange");

            // Inherited `text` on both derived types resolves to TMP_Text's setter. Patch() notices the repeat and just
            // marks the label bound, so these stay as a portability net for a TMP version that does override it.
            PatchProperty(tmpUgui, TmpUguiText, "Post_TmpUguiText");
            PatchProperty(tmpMesh, TmpMeshText, "Post_TmpMeshText");

            PatchMethod(tmpUgui, TmpUguiOnEnable, "OnEnable", null, "Post_TmpUguiOnEnable");
            PatchMethod(tmpMesh, TmpMeshOnEnable, "OnEnable", null, "Post_TmpMeshOnEnable");

            return Bound.Count - before;
        }

        internal static void Uninstall()
        {
            if (_harmony == null) { return; }
            try { _harmony.UnpatchSelf(); }
            catch (Exception e) { TextTapPlugin.Log.LogWarning("[llt-tap] unpatch failed: " + e.Message); }
            Bound.Clear();
            Patched.Clear();
            _harmony = null;
        }

        private static void PatchProperty(Type type, string label, string postfixName)
        {
            if (type == null || Bound.Contains(label)) { return; }
            var setter = type.GetProperty("text", BindingFlags.Public | BindingFlags.Instance);
            var method = setter == null ? null : setter.GetSetMethod();
            if (method == null)
            {
                TextTapPlugin.Log.LogWarning("[llt-tap] " + type.FullName + " has no settable `text`; " + label + " skipped");
                return;
            }
            Patch(method, label, postfixName);
        }

        private static void PatchMethod(Type type, string label, string name, Type[] args, string postfixName)
        {
            if (type == null || Bound.Contains(label)) { return; }
            var method = FindInHierarchy(type, name, args);
            if (method == null)
            {
                TextTapPlugin.Log.LogWarning("[llt-tap] " + type.FullName + "." + name + " not found; " + label + " skipped");
                return;
            }
            Patch(method, label, postfixName);
        }

        private static void Patch(MethodBase target, string label, string postfixName)
        {
            lock (Patched)
            {
                if (Patched.Contains(target))
                {
                    Bound.Add(label);
                    return;
                }

                try
                {
                    var postfix = new HarmonyMethod(
                        typeof(Patches).GetMethod(postfixName, BindingFlags.Static | BindingFlags.NonPublic));
                    _harmony.Patch(target, postfix: postfix);
                    Patched.Add(target);
                    Bound.Add(label);
                    TextTapPlugin.Log.LogInfo("[llt-tap] hooked " + label + " -> " + target.DeclaringType.FullName + "." + target.Name);
                }
                catch (Exception e)
                {
                    TextTapPlugin.Log.LogWarning("[llt-tap] could not hook " + label + ": " + e.Message);
                }
            }
        }

        private static MethodBase FindInHierarchy(Type type, string name, Type[] args)
        {
            var flags = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly;
            for (var current = type; current != null; current = current.BaseType)
            {
                MethodInfo method;
                try
                {
                    method = args == null
                        ? current.GetMethod(name, flags, null, Type.EmptyTypes, null)
                        : current.GetMethod(name, flags, null, args, null);
                }
                catch { method = null; }
                if (method != null) { return method; }
            }
            return null;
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

        private static void Post_UguiText(Component __instance) { Tap.Emit(__instance, UguiText); }
        private static void Post_UguiOnEnable(Component __instance) { Tap.Emit(__instance, UguiOnEnable); }
        private static void Post_UiElementsText(Component __instance) { Tap.Emit(__instance, UiElementsText); }
        private static void Post_TmpText(Component __instance) { Tap.Emit(__instance, TmpText); }
        private static void Post_TmpSetTextSb(Component __instance) { Tap.Emit(__instance, TmpSetTextSb); }
        private static void Post_TmpSetText(Component __instance) { Tap.Emit(__instance, TmpSetText); }
        private static void Post_TmpSetTextXyz(Component __instance) { Tap.Emit(__instance, TmpSetTextXyz); }
        private static void Post_TmpCharArray(Component __instance) { Tap.Emit(__instance, TmpCharArray); }
        private static void Post_TmpCharArrayRange(Component __instance) { Tap.Emit(__instance, TmpCharArrayRange); }
        private static void Post_TmpUguiText(Component __instance) { Tap.Emit(__instance, TmpUguiText); }
        private static void Post_TmpMeshText(Component __instance) { Tap.Emit(__instance, TmpMeshText); }
        private static void Post_TmpUguiOnEnable(Component __instance) { Tap.Emit(__instance, TmpUguiOnEnable); }
        private static void Post_TmpMeshOnEnable(Component __instance) { Tap.Emit(__instance, TmpMeshOnEnable); }
    }
}
