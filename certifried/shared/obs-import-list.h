#if 0
What is brought over from stock OBS Studio (Task 4.1), in one place for both readers:
  - the installer, certifried/installer/certifried-studio.iss, through Inno Setup preprocessor #include (CopyObsSettings,
    BrowserExcludeDirs);
  - the first-run wizard, certifried/plugins/certifried-bridge/src/firstrun (firstrun-rules.cpp).
Both copy from the stock OBS settings folder (only read) into the app config root:
  CF_OBS_IMPORT_DIRS    folders copied whole with robocopy (plugin_config without its obs-browser profile, which is
                        copied on its own without CF_BROWSER_CACHE_DIRS);
  CF_OBS_IMPORT_FILES   single files;
  CF_BROWSER_CACHE_DIRS folder names inside plugin_config/obs-browser that are never copied or backed up (robocopy /XD
                        names, any depth): caches and downloaded browser parts.
Items are separated by a vertical bar. The values must stay plain text that both preprocessors read the same way: no
backslash, no quote, no apostrophe, and no comment inside a define line.
#endif
#define CF_OBS_IMPORT_DIRS "basic|plugin_config|scripts"
#define CF_OBS_IMPORT_FILES "global.ini|user.ini"
#define CF_BROWSER_CACHE_DIRS "Cache|Code Cache|GPUCache|DawnCache|DawnGraphiteCache|DawnWebGPUCache|GraphiteDawnCache|GrShaderCache|ShaderCache|GPUPersistentCache|blob_storage|CacheStorage|ScriptCache|component_crx_cache|extensions_crx_cache|Crashpad|WasmTtsEngine|WidevineCdm|OnDeviceHeadSuggestModel"
