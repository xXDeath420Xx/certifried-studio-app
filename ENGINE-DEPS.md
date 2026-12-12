# Engine dependency release (not an app release)

This tag sits on an orphan commit so that `git describe` on any branch never sees it.
Its release holds a file the CertiFried Studio app build fetches by digest (certifried/engine/whisper-pin.json):

whisper-cpp-studio-0.2.32.tar.gz: the whisper.cpp files (whisper-server.exe and its DLLs) exactly as
CertiFried-Studio-Portable-0.2.32.exe (sha256 14d27e141a66325a4b6ab0077569eb8b4791955b549e001d19462759b4a76899)
ships them under resources/app.asar.unpacked/src/voice/whisper, packed by certifried/build/whisper-mirror.mjs.
sha256 15a894bfc065d1499785eea45d70ad2b4055e2c7cc1fd38c3fcd96b360fc4d18

Do not delete: app builds need it.
