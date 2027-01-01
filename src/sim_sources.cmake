# Added in our engine implementation (dedicated-server plan WPL.3, WPL.4,
# WPR.11): the simulation's translation units, SCFA_SIM_SOURCES:
# SCFA_ENGINE_SOURCES (sources.cmake, which must be included first) without the
# ones that exist only for the client (window, render device, UI, audio output,
# movies, the script debugger, the user world). The order of what remains is the
# engine's, so the static-init order is the Windows build's.
#
# A source is left out when it matches a _scfa_client_only_patterns entry and
# none of the _scfa_sim_patterns entries (sim code that lives in a client
# folder). What the sim still references in the files left out is the
# WPL.3/WPL.4 work list; those references are cut by splits, not by adding
# the client files back.

set(_scfa_client_only_patterns
  # Render backends, shader tooling and Effects 11.
  "^scfa/gal/"
  "/FX11/"
  # Render, UI, application shell, movies; the render-side terrain, water
  # and mesh code (the sim's map is moho/sim/STIMap, its blueprints
  # moho/resource).
  "^moho/render/"
  "^moho/ui/"
  "^moho/app/"
  "^moho/movie/"
  "^moho/terrain/"
  "^moho/mesh/"
  # Particle and beam drawing (the particle buffers the sim fills stay).
  "^moho/particles/(BeamRenderHelpers|ParticleRenderBuckets|ParticleRenderWorkItem|CWorldParticles|MovementDust|ParticleEffectPatch|ParticleLowRes|ParticleMerge|ParticleMergePatch|ParticleRampPatch|ParticleTrim|ParticleTrimCache|ParticleTrimPatch|PackedParticles)\\.cpp$"
  # Audio output (the sim's sound manager and parameters stay).
  "^moho/audio/(AudioEngine|AudioOutputWatch|CUserSoundManager|IUserSoundManager|XactClock|SofdecRuntime|SoundEngineResolve)\\.cpp$"
  # The script debugger's windows (Dear ImGui, issue #413).
  "^moho/misc/(ScrDebugWindow|ScrFileCtrl|ScrSourceCtrl|ScrWatchCtrl)\\.cpp$"
  # D3D device resources.
  "^moho/misc/ID3DDeviceResources\\.cpp$"
  # The user world: session, user-side armies, entities and units.
  "^moho/sim/(BeatAhead|CWldSession|ReplayTimeline|CWldSessionCommands|CWldSessionCore|CWldSessionRender|CWldSessionTypes|UICommandGraph|WldSessionControl|UserArmy|UserLuaArmies|UserLuaFiles|UserLuaQueries|UserLuaSession|UserLuaUi|UserLuaUnits|UserCommandIssue|UserCommandLuaFunctions|PlannedFactoryProxy|UserStartupRegistrations)\\.cpp$"
  # The user Lua state's decals (CreateDecal, moho.userDecal_methods).
  "^moho/script/(ScriptedDecal|ScriptedDecalTypeInfo)\\.cpp$"
  # Particle textures' render-device half (GetTexture).
  "^moho/resource/CParticleTextureDevice\\.cpp$"
  # Animated textures for terrain decals (render device texture cache).
  "^moho/animation/CAnimTexture\\.cpp$"
  # The time-bar panel (render device font and batcher).
  "^moho/misc/TimeBarRender\\.cpp$"
  # The sim driver's network-statistics HUD (render device font and batcher).
  "^moho/sim/SimDriverNetworkStats\\.cpp$"
  # The user's formation preview (drag orientation, preview instances).
  "^moho/sim/CFormation\\.cpp$"
  # The range-ring extractors (user entities' ranges for moho/render/RangeRenderer).
  "^moho/(misc|collision|ai|unit/core)/(Miscellaneous|Omni|Radar|CounterIntel|Intel|CombinedMilitary|Countermeasure|AirPlatform|Weapon|Range|Sonar)Extractor\\.cpp$"
  "^moho/entity/UserEntity\\.cpp$"
  "^moho/unit/core/(UserUnitCore|UserUnitLua|UserCommandQueue)\\.cpp$"
  # The client's console commands and variables (CConCommand.cpp keeps the console).
  "^moho/console/ClientConCommands\\.cpp$"
  # Sealed console lines (ConsoleTrail.cpp asks the user world for the player).
  "^moho/console/ConsoleTrail(Seal)?\\.cpp$"
  # The user world's vision (what the focus army sees, for drawing).
  "^moho/vision/VisionDB\\.cpp$"
  # The lobby, launcher link, its native peer links and LAN discovery (the game
  # connection and the replay stream stay).
  "^moho/net/(MatchLobby|MatchLobbyCarry|MatchLobbyLanFiles|MatchLobbyTypeInfo|MatchLobbyPeerFeatures|LauncherLink|NetlinkPeers|CDiscoveryService|CDiscoveryServiceTypeInfo)\\.cpp$"
  # The user world's client-manager UI callbacks (the interface's defaults stay).
  "^moho/net/CWldUiInterface\\.cpp$"
  # The user session's listeners (idle units, pause, selection) and its save data.
  "^moho/sim/(IdleUnitSelector|PauseListener|SelectionListener|SSessionSaveDataTypeInfo)\\.cpp$"
  # The front end's session launch, saves, replay recording and the copy of a replay (replay
  # playback setup is moho/misc/ReplaySessionSetup.cpp).
  "^moho/misc/(SessionStartup|ReplaySource)\\.cpp$"
  # The crash dialog (window, clipboard, shell; CrashReport.cpp writes the
  # report and the minidump without it).
  "^scfa/core/diagnostics/CrashReportDialog\\.cpp$"
  # The frame-stall sampler (SCFA_FRAME_SAMPLER; the client's frame loop marks it).
  "^scfa/core/diagnostics/FrameSampler\\.cpp$"
  # The report of a window that stops responding (the client's frame loop marks it).
  "^scfa/core/diagnostics/FreezeWatch\\.cpp$"
  # The application shell, its windows and the developer windows on SDL3 (issues #407, #412).
  "^platform/(shell|sdl)/"
  # The touch controls' gestures (issue #480).
  "^platform/touch/"
  # What the client asks of the system while a match runs (issue #931).
  "^platform/speed/"
  # The display that the window is on (issue #1113).
  "^platform/Edid\\.cpp$"
  "^platform/windows/(WindowSdl|Speed|Display)Windows\\.cpp$")

set(_scfa_sim_patterns
  # Decals the sim creates and expires (CDecalBuffer::CleanupTick runs on
  # the sim thread), their reflection and serialisers.
  "^moho/render/(CDecalBuffer|CDecalBufferSerializer|CDecalBufferTypeInfo|CDecalGroup|CDecalHandle|CDecalHandleSerializer|CDecalHandleTypeInfo|CDecalTypes|IDecalGroup|SDecalInfoTypeInfo)\\.cpp$"
  # The sim's half of the Lua dynamic lights (Sim::Tick, Sim's destructor and the Lua light methods call it; it draws
  # nothing and includes no render header).
  "^moho/render/lights/SimLights\\.cpp$"
  # The sim's half of the map environment (Sim::AdvanceBeat, Sim's destructor and the sim's Lua functions call it;
  # it draws nothing and includes no render header) and the settings' range checks both halves share. The light
  # arithmetic (EnvironmentModel.cpp) stays out: it takes sines and powers from the host, which sim code may not.
  "^moho/render/environment/(EnvironmentLua|EnvironmentSpec)\\.cpp$"
  # The base of the sim's debug overlays (moho/debug, RDebugCollision, ...).
  "^moho/render/RDebugOverlay\\.cpp$"
  # Transform and camera geometry the sim computes with (entity transforms,
  # effect culling against the sync filter's cameras).
  "^moho/render/camera/(VTransform|GeomCamera3)\\.cpp$"
  # The application base (IWinApp): identity strings and the common services
  # (log file, reflection types, resource manager, data search paths) every
  # engine program sets up, headless and the game server among them.
  "^moho/app/IWinApp\\.cpp$"
  # The emitter curve, parameter and type enums' reflection (the effect emitters the sim
  # creates take them by name from Lua; a saved sim writes each emitter's EmitterType).
  "^moho/render/(EBeamParamTypeInfo|EEmitterCurveTypeInfo|EEmitterParamTypeInfo|EmitterTypeTypeInfo)\\.cpp$"
  # The texture scroll enum's reflection (an entity's CTextureScroller is sim state; a saved
  # sim writes each scroller's EScrollType).
  "^moho/ui/EScrollTypeTypeInfo\\.cpp$"
  # SFD movie headers (MOV_GetDuration, behind the core Lua set's GetMovieDuration).
  "^moho/movie/sfd/(SfdHeaderParser|SfdHeaderInfo)\\.cpp$")

set(SCFA_SIM_SOURCES "")
foreach(_src IN LISTS SCFA_ENGINE_SOURCES)
  set(_keep TRUE)
  foreach(_pattern IN LISTS _scfa_client_only_patterns)
    if(_src MATCHES "${_pattern}")
      set(_keep FALSE)
      break()
    endif()
  endforeach()
  if(NOT _keep)
    foreach(_pattern IN LISTS _scfa_sim_patterns)
      if(_src MATCHES "${_pattern}")
        set(_keep TRUE)
        break()
      endif()
    endforeach()
  endif()
  if(_keep)
    list(APPEND SCFA_SIM_SOURCES "${_src}")
  endif()
endforeach()
