{
  "targets": [{
    "target_name": "macadam",
    "defines": [ "NODE_API_EXPERIMENTAL_NOGC_ENV_OPT_OUT" ],
    "conditions": [
      ['OS=="linux"', {
        "sources": [ "src/macadam_util.cc", "src/macadam.cc", "src/capture_promise.cc", "src/playback_promise.cc", "src/timecode.cc", "decklink/Linux/include/DeckLinkAPIDispatch.cpp" ],
        "link_settings": { "ldflags": [ "-lm -ldl -lpthread" ] },
        "include_dirs": [ "decklink/Linux/include" ]
      }],
      ['OS=="win"', {
        "sources": [ "src/macadam_util.cc", "src/macadam.cc", "src/capture_promise.cc", "src/playback_promise.cc", "src/timecode.cc", "decklink/Win/include/DeckLinkAPI_i.c" ],
        "configurations": { "Release": { "msvs_settings": { "VCCLCompilerTool": { "RuntimeTypeInfo": "true" } } } },
        "include_dirs": [ "decklink/Win/include" ]
      }]
    ]
  }]
}
