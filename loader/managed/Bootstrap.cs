using System;
using System.Collections.Generic;
using System.IO;
using UnityEngine;
using UnityEngine.LowLevel;

namespace Llt
{
    /// <summary>
    /// RX-5 entry point, invoked by LltTap.Native.dll through mono_runtime_invoke — on the injected worker thread, not on
    /// Unity's main thread. Everything Unity-side has to wait for a main-thread callback, so this only builds a pump:
    /// a PlayerLoop system, with Camera.onPreCull as a fallback for a pipeline that ignores the loop. The first tick
    /// creates the polling component, then the pump detaches itself.
    ///
    /// That is the whole trick that replaces BepInEx: BepInEx exists so a game started from its doorstop gets a
    /// MonoBehaviour on the main thread; Unity already publishes a per-frame callback, so we borrow that instead of
    /// requiring a restart.
    /// </summary>
    public static class Bootstrap
    {
        private static readonly object Sync = new object();
        private static bool _created;
        private static bool _cameraAttached;
        private static string _logPath;
        private static string _outputPath;

        internal static string OutputPath { get { return _outputPath; } }

        /// <summary>Called by the native loader. No parameters: mono_runtime_invoke passes an empty argument array.</summary>
        public static void Start()
        {
            string directory = Path.GetDirectoryName(typeof(Bootstrap).Assembly.Location);
            string documents = Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments);
            _logPath = Path.Combine(documents, "llt-tap-injected-log.txt");
            _outputPath = Path.Combine(documents, "llt-tap-injected.jsonl");

            // Appended, not deleted: the native loader has already written its lines to this same file.
            Log("---- injected run " + DateTime.Now.ToString("yyyy-MM-dd HH:mm:ss") + ", assembly in " + directory + " ----");

            bool pumped = false;

            try
            {
                pumped = InstallPlayerLoop();
                Log(pumped ? "PlayerLoop system installed" : "PlayerLoop: Update phase not found, falling back");
            }
            catch (Exception e) { Log("PlayerLoop failed: " + e.Message); }

            try
            {
                Camera.onPreCull += OnCameraPreCull;
                _cameraAttached = true;
                pumped = true;
                Log("Camera.onPreCull fallback attached");
            }
            catch (Exception e) { Log("Camera.onPreCull failed: " + e.Message); }

            Log(pumped ? "waiting for the first main-thread tick" : "FAILED: no main-thread pump");
        }

        private static bool InstallPlayerLoop()
        {
            var loop = PlayerLoop.GetCurrentPlayerLoop();
            if (loop.subSystemList == null) { return false; }

            var tick = new PlayerLoopSystem
            {
                type = typeof(Bootstrap),
                updateDelegate = new PlayerLoopSystem.UpdateFunction(Tick)
            };

            for (int i = 0; i < loop.subSystemList.Length; i++)
            {
                if (loop.subSystemList[i].type != typeof(UnityEngine.PlayerLoop.Update)) { continue; }

                var phase = loop.subSystemList[i];
                var systems = new List<PlayerLoopSystem>(phase.subSystemList ?? new PlayerLoopSystem[0]);
                systems.Add(tick);
                phase.subSystemList = systems.ToArray();
                loop.subSystemList[i] = phase;
                PlayerLoop.SetPlayerLoop(loop);
                return true;
            }

            return false;
        }

        private static void OnCameraPreCull(Camera camera) { Tick(); }

        /// <summary>Runs on Unity's main thread, every frame, until the poller exists.</summary>
        private static void Tick()
        {
            lock (Sync)
            {
                if (_created) { return; }
                _created = true;
            }

            try
            {
                var host = new GameObject("llt-tap");
                UnityEngine.Object.DontDestroyOnLoad(host);
                host.AddComponent<TextPoller>();
                Log("TextPoller created on the main thread");
            }
            catch (Exception e)
            {
                Log("creating TextPoller failed: " + e.Message);
            }

            if (_cameraAttached)
            {
                try { Camera.onPreCull -= OnCameraPreCull; _cameraAttached = false; } catch { }
                Log("Camera.onPreCull fallback detached");
            }
        }

        internal static void Log(string message)
        {
            try
            {
                File.AppendAllText(_logPath, DateTime.Now.ToString("HH:mm:ss.fff") + "  " + message + Environment.NewLine);
            }
            catch { }
        }
    }
}
