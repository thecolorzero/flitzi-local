{
  "targets": [{
    "target_name": "fzengine",
    "defines": [ "NODE_API_EXPERIMENTAL_NOGC_ENV_OPT_OUT", "UNICODE", "_UNICODE" ],
    "conditions": [
      ['OS=="win"', {
        "sources": [ "src/engine.cpp", "src/binding.cc", "../macadam/decklink/Win/include/DeckLinkAPI_i.c" ],
        "include_dirs": [ "../macadam/decklink/Win/include" ],
        "libraries": [ "d3d11.lib", "dxgi.lib", "d3dcompiler.lib", "winmm.lib", "ole32.lib", "oleaut32.lib", "user32.lib" ],
        "configurations": { "Release": { "msvs_settings": { "VCCLCompilerTool": { "RuntimeTypeInfo": "true", "ExceptionHandling": 1, "AdditionalOptions": [ "/std:c++17", "/utf-8" ] } } } }
      }]
    ]
  }]
}
