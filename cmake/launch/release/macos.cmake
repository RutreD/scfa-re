# The app for a Mac with Apple silicon, in a .zip that keeps its signature and its links. It is signed for no one in
# particular; tools/release/macos/sign.sh signs it anew with the project's Developer ID.
set(SCFA_RELEASE_HOSTS macos)

function(scfa_release_pack package build folder version suffix)
  set(app "<name>")
  set(oldest "<oldest macOS>")
  if(NOT SCFA_DRY_RUN)
    scfa_cached("${build}" SCFA_MACOS_APP_NAME app)
    scfa_cached("${build}" CMAKE_OSX_DEPLOYMENT_TARGET oldest)
  endif()
  # A released program and C++'s library, which is a file of the system, have to use one memory: only such a build shows it.
  scfa_run_logged("" "release-${package}-memory-build" cmake --build "${build}" --target scfa_library_memory_tests)
  scfa_run_logged("" "release-${package}-memory-test" "${build}/scfa_library_memory_tests")
  set(name "scfa-engine-${version}-${package}${suffix}.zip")
  scfa_run("" ditto -c -k --keepParent "${build}/${app}.app" "${SCFA_RELEASES}/${name}")
  scfa_run("" ditto -x -k "${SCFA_RELEASES}/${name}" "${folder}") # what people get is what is looked into
  scfa_run("" codesign --verify --deep --strict "${folder}/${app}.app")
  scfa_run("" bash tools/release/macos/check-app.sh "${folder}/${app}.app" "${oldest}")
  scfa_release_has_typeface("${folder}" "${app}.app/Contents/Resources/scfa-ui.nx2")
  scfa_release_has_licences("${folder}/${app}.app/Contents/Resources/licenses" macos)
  scfa_release_made("${name}" "${package}${suffix}/${app}.app")
endfunction()
