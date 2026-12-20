using System;
using BepInEx;
using BepInEx.Logging;
using UnityEngine;

namespace Llt.TextTap
{
    /// <summary>
    /// RX-2: sends every text a Unity text component is set to a local receiver as one JSON line.
    /// Capture only — it never writes text back to the game, never translates, and never touches memory.
    /// </summary>
    [BepInPlugin(PluginGuid, "LLT Text Tap", "0.1.0")]
    public class TextTapPlugin : BaseUnityPlugin
    {
        internal const string PluginGuid = "llt.texttap";

        internal static ManualLogSource Log;

        private float _nextInstallAttempt;

        private void Awake()
        {
            Log = Logger;
            Tap.Start();
            ModelDump.Initialize();
            Log.LogInfo("[llt-tap] started; jsonl mirror is " + Tap.MirrorPath);

            // TMP is usually loaded by the time plugins run, but a game may load it from its first scene. Install
            // what is resolvable now and retry once a second until everything is bound, then stop trying.
            Install();
        }

        private void Update()
        {
            // The model dump touches Unity objects, so it has to run on the main thread; the tap's writer is separate.
            ModelDump.Tick();

            if (Patches.AllBound) { return; }
            if (Time.realtimeSinceStartup < _nextInstallAttempt) { return; }
            _nextInstallAttempt = Time.realtimeSinceStartup + 1f;
            Install();
        }

        private void Install()
        {
            int bound = Patches.Install();
            if (Patches.AllBound || bound == 0)
            {
                Log.LogInfo("[llt-tap] hooks bound: " + Patches.BoundList);
            }
        }

        private void OnDestroy()
        {
            Patches.Uninstall();
            Tap.Stop();
            Log.LogInfo("[llt-tap] emitted " + Tap.Emitted + " line(s), dropped " + Tap.Dropped);
            Log.LogInfo("[llt-tap] model dumps " + ModelDump.Dumps + ", failures " + ModelDump.Failures);
        }
    }
}
