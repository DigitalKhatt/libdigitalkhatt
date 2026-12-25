# Both the component and the full Mushaf run on the main thread or in a worker.
# All C++ sources linked into one module must agree on the exception ABI.
function(digitalkhatt_browser_module target)
  target_link_libraries(${target} PRIVATE digitalkhatt::otlayout)
  target_compile_options(${target} PRIVATE -fexceptions)
  target_compile_definitions(${target} PRIVATE HB_NO_PRAGMA_GCC_DIAGNOSTIC_ERROR COMPILING_DLL)
  target_link_options(${target} PRIVATE
    --bind -sDISABLE_EXCEPTION_CATCHING=0 -sALLOW_MEMORY_GROWTH=1
    # Old Madina expands nested derived glyphs on the C++ stack.
    -sSTACK_SIZE=1048576 "-sEXPORTED_RUNTIME_METHODS=FS,getExceptionMessage"
    -sMODULARIZE=1 -sEXPORT_ES6=1 -sENVIRONMENT=web,worker
    $<$<CONFIG:Debug>:-g>)
endfunction()
