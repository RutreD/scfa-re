# The app for Android, signed with this computer's debug key: whoever publishes it signs it anew with the project's.
set(SCFA_RELEASE_HOSTS macos linux windows)

function(scfa_release_pack package build folder version suffix)
  set(gradle ./gradlew)
  if(SCFA_HOST MATCHES "^windows")
    set(gradle gradlew.bat)
  endif()
  scfa_run_logged("" "release-${package}-app" cmake -E chdir android "${gradle}" --no-daemon assembleRelease
    "-PscfaVersion=${version}" "-PscfaBuildDir=${build}")
  set(name "scfa-engine-${version}-${package}${suffix}.apk")
  scfa_run("" cmake -E copy android/app/build/outputs/apk/release/app-release.apk "${SCFA_RELEASES}/${name}")
  scfa_run("" cmake -E chdir "${folder}" cmake -E tar xf "../${name}")
  scfa_release_has("${folder}" lib/arm64-v8a/libscfa_client.so lib/arm64-v8a/libdxcompiler.so
    assets/engine/scfa-lua.nx2)
  scfa_release_has_typeface("${folder}" assets/engine/scfa-ui.nx2)
  scfa_release_has_licences("${folder}/assets/licenses" android)
  scfa_release_made("${name}")
endfunction()
