-- Tests automatiques de rvfCubaseLayout, lancés par run_tests.ps1 dans un REAPER à part (copié en
-- Scripts/__startup.lua). Deux démarrages : phase 1 = tous les essais, phase 2 = fenêtres retrouvées.
-- Rapport : <ressources>/report_<phase>.txt (« PASS » / « FAIL » / « INFO »), « DONE » à la fin.
local res = reaper.GetResourcePath()
if not reaper.file_exists(res .. "/rvf_test_marker") then return end   -- jamais hors du dossier de test

local PREFIX = "rvfCubaseLayout: "
local WINDOWS = { "TRACKLIST", "LEFTZONE", "MIXCONSOLE", "TRANSPORT", "TOOLBAR", "LOWERZONE", "SETTINGS",
                  "AUDIOCONNECTIONS", "SHAPES", "MODULATORS" }
local IDENTS = { "Arrange", "LeftZone", "MixConsole", "Transport", "Toolbar", "Editor", "Settings",   -- ordre de WINDOWS
                 "AudioConnections", "Shapes", "Modulators" }
local OTHERS = { "CHANNEL", "INSPECTOR", "UI_BIGGER", "UI_SMALLER", "UI_RESET", "TOGGLE_MONITOR", "HUB",
  "IMPORT_DAWPROJECT", "IMPORT_PTX", "AUTO_FADES", "DELAYCOMP", "CONSTRAIN_DELAYCOMP", "EXPORT_MIXDOWN", "CHANNEL_EQ",
  "TOGGLE_DISABLE", "AQ", "BUNDLE", "BUNDLE_LOAD", "EDIT_ITEM", "ADD_INSTRUMENT_TRACK", "TOOLDO_SPLIT",
  "SPLIT_HOVERED", "REMOVE_SILENCE", "REMOVE_SILENCE_SETTINGS", "TOOLDO_GLUE", "TOOLDO_ERASE", "TOOLDO_MUTE",
  "TOOLDO_ZOOMIN", "TOOLDO_ZOOMOUT" }
local REMOVED = { "cc1", "stem sep", "preset hub", "reference compare", "mastering", "print mix", "songcycle",
                  "polyloop", "rvfremote", "remote session", "rvfreaperlayout" }

local phaseFile = res .. "/phase.txt"
local pf = io.open(phaseFile); local phase = pf and tonumber(pf:read("a")) or 1; if pf then pf:close() end
local out = assert(io.open(res .. "/report_" .. phase .. ".txt", "w"))
local function log(kind, msg) out:write(kind, "\t", msg, "\n"); out:flush() end
local function check(ok, msg) log(ok and "PASS" or "FAIL", msg); return ok end

local function cmd(id) return reaper.NamedCommandLookup("_RVF_STUDIO_" .. id) end
local function run(id) reaper.Main_OnCommand(cmd(id), 0) end
local function isOn(id) return reaper.GetToggleCommandState(cmd(id)) == 1 end

-- File d'étapes : chacune s'exécute après un délai (les fenêtres ont le temps de se dessiner)
local steps, nstep = {}, 0
local function step(name, delay, fn) steps[#steps + 1] = { name = name, delay = delay, fn = fn } end
local function quit()
  log("DONE", "phase " .. phase); out:close()
  local f = io.open(phaseFile, "w"); f:write(phase + 1); f:close()
  reaper.Main_OnCommand(40004, 0)   -- File: Quit REAPER
end
local due
local t0 = reaper.time_precise()
local function loop()
  if reaper.time_precise() >= due then
    nstep = nstep + 1
    local s = steps[nstep]
    if not s then return quit() end
    log("STEP", string.format("%s\t%.1f s", s.name, reaper.time_precise() - t0))   -- écrit avant : en cas de plantage, la dernière étape est connue
    local ok, err = pcall(s.fn)
    if not ok then check(false, s.name .. ": script error: " .. tostring(err)) end
    due = reaper.time_precise() + (steps[nstep + 1] and steps[nstep + 1].delay or 0.5)
  end
  reaper.defer(loop)
end

-- WAV mono 16 bits : son, 1 s de silence, son
local function writeWav(path)
  local sr, data = 44100, {}
  for i = 0, sr * 3 - 1 do
    local t = i / sr
    data[#data + 1] = string.pack("<i2", (t < 1 or t >= 2) and math.floor(12000 * math.sin(2 * math.pi * 220 * t)) or 0)
  end
  local pcm = table.concat(data)
  local f = assert(io.open(path, "wb"))
  f:write("RIFF", string.pack("<I4", 36 + #pcm), "WAVEfmt ", string.pack("<I4I2I2I4I4I2I2", 16, 1, 1, sr, sr * 2, 2, 16),
          "data", string.pack("<I4", #pcm), pcm)
  f:close()
end

-- Photo demandée au module de test macOS (shot_mac.mm) ; sans effet sous Windows
local function shot(name) local f = io.open(res .. "/shot_request", "w"); f:write(name); f:close() end

local isMac = reaper.GetOS():find("OSX") ~= nil or reaper.GetOS():find("macOS") ~= nil
local function put(path, text) local f = assert(io.open(path, "wb")); f:write(text); f:close() end
local function openFile() local _, p = reaper.EnumProjects(-1); return p end
local function audioFile()   -- fichier du premier item audio du projet ouvert
  for i = 0, reaper.CountMediaItems(0) - 1 do
    local tk = reaper.GetActiveTake(reaper.GetMediaItem(0, i))
    if tk and not reaper.TakeIsMIDI(tk) then return reaper.GetMediaSourceFileName(reaper.GetMediaItemTake_Source(tk), "") end
  end
  return ""
end

local function drawnWindows()   -- identifiant -> images dessinées (rvf_PerfReport)
  local p, t = res .. "/perf.txt", {}
  reaper.rvf_PerfReport(p)
  for l in io.lines(p) do local n, c = l:match("^(rvfStudio_[^\t]+)\t(%d+)"); if n then t[n] = tonumber(c) end end
  return t
end

local function dbl() return reaper.GetMouseModifier("MM_CTX_ITEM_DBLCLK", 0) end
local dblBefore
local wav, rpp = res .. "/test_audio.wav", res .. "/test_project.rpp"
local audioItem, nItems, vol

if phase == 1 then
  step("extension loaded", 3, function()
    log("INFO", "REAPER " .. reaper.GetAppVersion() .. ", resource path " .. res)
    check(reaper.rvf_ImportDAWproject ~= nil, "ReaScript API registered")
    local missing, badName = {}, {}
    local function verify(id)
      local c = cmd(id)
      if c == 0 then missing[#missing + 1] = id return end
      local n = reaper.kbd_getTextFromCmd(c, 0) or ""
      if not n:find(PREFIX, 1, true) then badName[#badName + 1] = id .. "=" .. n end
    end
    for _, id in ipairs(WINDOWS) do verify(id) end
    for _, id in ipairs(OTHERS) do verify(id) end
    check(#missing == 0, "every action is registered " .. table.concat(missing, ", "))
    check(#badName == 0, "action names start with \"" .. PREFIX .. "\" " .. table.concat(badName, ", "))
    local left, i = {}, 0
    while true do
      local c, n = reaper.kbd_enumerateActions(0, i)
      if not c or c == 0 then break end
      if n:lower():find("rvf", 1, true) then
        for _, r in ipairs(REMOVED) do if n:lower():find(r, 1, true) then left[#left + 1] = n end end
      end
      i = i + 1
    end
    check(i > 1000 and #left == 0, "no action left from a removed feature (" .. i .. " actions read) " .. table.concat(left, ", "))
  end)
  step("test project", 0.5, function()
    dblBefore = dbl()
    log("INFO", "REAPER double-click on an item: " .. tostring(dblBefore))
    writeWav(wav)
    for i = 0, 3 do reaper.InsertTrackAtIndex(i, true) end
    for i, n in ipairs({ "Folder", "Audio", "MIDI", "FX" }) do
      reaper.GetSetMediaTrackInfo_String(reaper.GetTrack(0, i - 1), "P_NAME", n, true)
    end
    reaper.SetMediaTrackInfo_Value(reaper.GetTrack(0, 0), "I_FOLDERDEPTH", 1)
    reaper.SetMediaTrackInfo_Value(reaper.GetTrack(0, 3), "I_FOLDERDEPTH", -1)
    reaper.SetOnlyTrackSelected(reaper.GetTrack(0, 1))
    reaper.SetEditCurPos(0, false, false)
    reaper.InsertMedia(wav, 0)
    audioItem = reaper.GetTrackMediaItem(reaper.GetTrack(0, 1), 0)
    check(audioItem ~= nil, "audio item created")
    local mi = reaper.CreateNewMIDIItemInProj(reaper.GetTrack(0, 2), 0, 4)
    local tk = reaper.GetActiveTake(mi)
    for i = 0, 7 do reaper.MIDI_InsertNote(tk, false, false, i * 480, i * 480 + 400, 0, 60 + i, 60 + i * 8, true) end
    reaper.MIDI_Sort(tk)
    check(reaper.TrackFX_AddByName(reaper.GetTrack(0, 3), "ReaEQ", false, -1) >= 0, "stock plug-in inserted")
    reaper.UpdateArrange()
  end)
  step("close every window", 0.5, function() for _, id in ipairs(WINDOWS) do if isOn(id) then run(id) end end end)
  for _, id in ipairs(WINDOWS) do
    step("open " .. id, 0.2, function() run(id) end)
    step("check " .. id, 0.4, function() check(isOn(id), "window opens: " .. id); shot("win_" .. id) end)
  end
  step("drawing reset", 0.3, function() reaper.rvf_PerfReset() end)
  step("drawing", 1.5, function()
    local n = 0
    for w, c in pairs(drawnWindows()) do n = n + 1; log("INFO", w .. ": " .. c .. " frames") end
    check(n >= #WINDOWS, n .. " windows open, " .. #WINDOWS .. " expected at least")
  end)
  -- Vues de l'éditeur et de l'Inspector selon la sélection
  for t, what in pairs({ [1] = "audio", [2] = "MIDI" }) do
    step("edit the " .. what .. " item", 0.5, function()
      reaper.Main_OnCommand(40289, 0)   -- Item: Unselect all
      reaper.SetMediaItemSelected(reaper.GetTrackMediaItem(reaper.GetTrack(0, t), 0), true)
      reaper.SetOnlyTrackSelected(reaper.GetTrack(0, t))
      run("EDIT_ITEM")
    end)
    step("check the " .. what .. " editor", 1.5, function() check(isOn("LOWERZONE"), "editor open on the " .. what .. " item")
      check(not reaper.MIDIEditor_GetActive(), "REAPER's MIDI editor stays closed (" .. what .. ")"); shot("editor_" .. what) end)
  end
  -- Hauteurs changées sous notre vue : REAPER doit recalculer la place des items (sinon la souris ne les trouve plus)
  local function itemsFollow(what)
    for i = 1, 2 do
      local tr = reaper.GetTrack(0, i)
      local it, h = reaper.GetTrackMediaItem(tr, 0), reaper.GetMediaTrackInfo_Value(tr, "I_TCPH")
      local b = reaper.GetMediaItemInfo_Value(it, "I_LASTY") + reaper.GetMediaItemInfo_Value(it, "I_LASTH")
      check(math.abs(h - b) <= 12, string.format("%s: item bottom %d in a track of %d (track %d)", what, b, h, i + 1))
    end
  end
  local function heights(h)
    for i = 0, 3 do reaper.SetMediaTrackInfo_Value(reaper.GetTrack(0, i), "I_HEIGHTOVERRIDE", h) end
    reaper.TrackList_AdjustWindows(false)
  end
  step("small tracks", 0.2, function() for _, id in ipairs(WINDOWS) do if id ~= "TRACKLIST" and isOn(id) then run(id) end end heights(34) end)
  step("check small tracks", 1.2, function() itemsFollow("smaller tracks") end)
  step("tall tracks", 0.1, function() heights(70) end)
  step("check tall tracks", 1.2, function() itemsFollow("taller tracks"); for _, id in ipairs(WINDOWS) do if not isOn(id) then run(id) end end end)
  -- Vrai double-clic (messages envoyés par run_tests.ps1, Windows) sur l'item MIDI, notre éditeur fermé
  step("double-click", 0.5, function()
    log("INFO", "double-click with the layout: " .. tostring(dbl()))
    check(dbl() ~= dblBefore, "double-click on an item is assigned to the rvf Editor")
    if isMac then return end
    if isOn("LOWERZONE") then run("LOWERZONE") end
    local tr = reaper.GetTrack(0, 2)
    put(res .. "/dblclick_request", "40 " .. math.floor(reaper.GetMediaTrackInfo_Value(tr, "I_TCPY") + reaper.GetMediaTrackInfo_Value(tr, "I_TCPH") / 2))
  end)
  step("check double-click", 2, function()
    if isMac then return end
    check(isOn("LOWERZONE") and not reaper.MIDIEditor_GetActive(), "double-click on a MIDI item opens the rvf Editor")
    run("TRACKLIST")
  end)
  step("double-click restored", 1.2, function()
    if isMac then return end
    check(dbl() == dblBefore, "closing Tracks + Timeline gives REAPER's double-click back: " .. tostring(dbl()))
    run("TRACKLIST")
  end)
  step("play", 0.8, function()
    reaper.SetMediaTrackInfo_Value(reaper.GetMasterTrack(0), "B_MUTE", 1)   -- silencieux (vraie carte son sur macOS)
    reaper.SetEditCurPos(0, false, false)   -- depuis le début : la lecture s'arrête à la fin du projet
    reaper.Main_OnCommand(1007, 0)
  end)
  local tPlay, posPlay
  step("drawing while playing", 0.5, function() reaper.rvf_PerfReset(); tPlay, posPlay = reaper.time_precise(), reaper.GetPlayPosition() end)
  step("stop", 1.5, function()
    local dt, txt, best = reaper.time_precise() - tPlay, {}, 0
    for w, n in pairs(drawnWindows()) do
      txt[#txt + 1] = string.format("%s %.0f", w:gsub("rvfStudio_", ""), n / dt)
      best = math.max(best, n / dt)
    end
    table.sort(txt)
    log("INFO", string.format("play state %d, position %.2f -> %.2f in %.2f s", reaper.GetPlayState(), posPlay, reaper.GetPlayPosition(), dt))
    log("INFO", "frames per second while playing: " .. table.concat(txt, ", "))
    check(reaper.GetPlayState() == 1, "still playing at the end of the measurement")
    check(best >= 20, string.format("animated windows drawn while playing (%.0f fps)", best))
    reaper.Main_OnCommand(1016, 0)
  end)
  for _, id in ipairs({ "OBJECT", "SPLIT", "DRAW", "OBJECT" }) do
    step("tool " .. id, 0.3, function() run("TOOL_" .. id) end)
    step("check tool " .. id, 0.4, function() check(isOn("TOOL_" .. id), "mouse tool selected: " .. id)
      if isMac then put(res .. "/cursor_request", "cursor_" .. id) end
    end)
  end
  -- Lane d'automation : Tracks + Timeline laisse voir celle de REAPER par un trou
  step("volume lane", 0.4, function()
    reaper.SetOnlyTrackSelected(reaper.GetTrack(0, 1))
    reaper.Main_OnCommand(40406, 0)   -- Track: Toggle track volume envelope visible
  end)
  step("check volume lane", 1, function()
    check(reaper.GetTrackEnvelopeByName(reaper.GetTrack(0, 1), "Volume") ~= nil, "volume envelope shown"); shot("lane")
  end)
  step("hide volume lane", 0.6, function() reaper.Main_OnCommand(40406, 0) end)
  step("volume lane hidden", 0.8, function() shot("lane_hidden") end)
  for _, id in ipairs({ "AQ", "CONSTRAIN_DELAYCOMP" }) do
    local before
    step("toggle " .. id, 0.4, function()
      reaper.SetOnlyTrackSelected(reaper.GetTrack(0, 3)); before = isOn(id); run(id)
    end)
    step("toggle back " .. id, 0.8, function() check(isOn(id) ~= before, id .. " turns on"); run(id) end)
    step("check " .. id, 0.8, function() check(isOn(id) == before, id .. " turns off") end)
  end
  -- Disable Track : l'action n'a pas d'état coché, on regarde la piste (plugins hors ligne, piste muette)
  local function disabled()
    local tr = reaper.GetTrack(0, 3)
    return reaper.TrackFX_GetOffline(tr, 0) and reaper.GetMediaTrackInfo_Value(tr, "B_MUTE") == 1
  end
  step("disable track", 0.4, function() reaper.SetOnlyTrackSelected(reaper.GetTrack(0, 3)); run("TOGGLE_DISABLE") end)
  step("enable track", 0.8, function() check(disabled(), "Disable Track: plug-in offline, track muted"); run("TOGGLE_DISABLE") end)
  step("check enable track", 0.8, function()
    local tr = reaper.GetTrack(0, 3)
    check(not reaper.TrackFX_GetOffline(tr, 0) and reaper.GetMediaTrackInfo_Value(tr, "B_MUTE") == 0, "Enable Track: back to normal")
  end)
  step("remove silence", 0.4, function()
    reaper.Main_OnCommand(40289, 0)
    nItems = reaper.CountTrackMediaItems(reaper.GetTrack(0, 1))
    reaper.SetMediaItemSelected(reaper.GetTrackMediaItem(reaper.GetTrack(0, 1), 0), true)
    run("REMOVE_SILENCE")
  end)
  step("check remove silence", 1, function()
    local n = reaper.CountTrackMediaItems(reaper.GetTrack(0, 1))
    check(n == nItems + 1, "Remove Silence: " .. nItems .. " -> " .. n .. " items")
    reaper.Main_OnCommand(40029, 0)   -- Undo
  end)
  step("check undo", 0.6, function()
    check(reaper.CountTrackMediaItems(reaper.GetTrack(0, 1)) == nItems, "one undo restores the item")
  end)
  for _, id in ipairs({ "UI_BIGGER", "UI_SMALLER", "UI_RESET" }) do step(id, 0.6, function() run(id) end) end
  step("save", 1, function()
    vol = 0.5
    reaper.SetMediaTrackInfo_Value(reaper.GetTrack(0, 1), "D_VOL", vol)
    reaper.Main_SaveProjectEx(0, rpp, 0)
    check(reaper.file_exists(rpp), "project saved")
  end)
  step("reopen", 0.5, function() reaper.Main_openProject("noprompt:" .. rpp) end)
  step("check reopen", 2, function()
    check(reaper.CountTracks(0) == 4 and reaper.CountMediaItems(0) == 2, "project reopened: 4 tracks, 2 items")
    check(math.abs(reaper.GetMediaTrackInfo_Value(reaper.GetTrack(0, 1), "D_VOL") - vol) < 1e-6, "track volume kept")
    -- « Ouverte » et non « visible » : dans un docker à onglets, une fenêtre derrière une autre a son action éteinte
    local open = drawnWindows()
    for _, w in ipairs(IDENTS) do check(open["rvfStudio_" .. w] ~= nil, "still open after the project load: " .. w) end
  end)
  -- Instantané des fenêtres ouvertes, comparé au démarrage suivant
  -- Session Pro Tools synthétique, écrite par run_tests.ps1 avec ptx_tests.exe (facultatif)
  local ptx = nil
  do local i = 0
    while true do
      local f = reaper.EnumerateFiles(res .. "/ptx", i); if not f then break end
      if f:lower():match("%.ptx$") then ptx = res .. "/ptx/" .. f end
      i = i + 1
    end
  end
  if ptx then
    step("import .ptx", 0.5, function() reaper.Main_openProject("noprompt:" .. ptx) end)
    step("check .ptx", 2, function()
      local n, items, offline = reaper.CountTracks(0), reaper.CountMediaItems(0), 0
      for i = 0, items - 1 do
        local src = reaper.GetMediaItemTake_Source(reaper.GetActiveTake(reaper.GetMediaItem(0, i)))
        if not reaper.file_exists(reaper.GetMediaSourceFileName(src, "")) then offline = offline + 1 end
      end
      for i = 0, n - 1 do local _, nm = reaper.GetTrackName(reaper.GetTrack(0, i)); log("INFO", "ptx track " .. (i + 1) .. ": " .. nm) end
      check(n > 0 and items > 0, "Pro Tools session opened: " .. n .. " tracks, " .. items .. " items")
      check(offline == 0, "audio files of the session found (" .. offline .. " missing)")
      check(reaper.IsProjectDirty(0) ~= 0, "imported project marked as unsaved")
      reaper.Main_openProject("noprompt:" .. rpp)   -- rien à enregistrer à la fermeture
    end)
  else log("INFO", "Pro Tools import not tested (build the ptx_tests target first)") end
  -- Import DAWproject : archive fabriquée ici (nom accentué), un fichier audio et un item MIDI
  local daw = res .. "/daw"
  step("import .dawproject", 2, function()
    reaper.RecursiveCreateDirectory(daw .. "/src/audio", 0)
    writeWav(daw .. "/src/audio/voice.wav")
    put(daw .. "/src/project.xml", [[<?xml version="1.0" encoding="UTF-8"?>
<Project version="1.0"><Application name="Test" version="1.0"/>
<Transport><Tempo value="100"/><TimeSignature numerator="3" denominator="4"/></Transport>
<Structure>
<Track id="t1" name="Voix &amp; ch&#339;ur" contentType="audio"><Channel id="c1" role="regular" destination="cm"><Volume value="0.5"/></Channel></Track>
<Track id="t2" name="Piano" contentType="notes"><Channel id="c2" role="regular" destination="cm"/></Track>
<Track id="tm" name="Master"><Channel id="cm" role="master"/></Track>
</Structure>
<Arrangement><Lanes timeUnit="seconds">
<Lanes track="t1"><Clips><Clip time="1" duration="2" name="Voice"><Audio duration="3" sampleRate="44100" channels="1"><File path="audio/voice.wav"/></Audio></Clip></Clips></Lanes>
<Lanes track="t2"><Clips><Clip time="0" duration="2" name="Notes"><Notes timeUnit="seconds"><Note time="0" duration="0.5" key="60" vel="0.8"/></Notes></Clip></Clips></Lanes>
</Lanes></Arrangement></Project>]])
    local tar = isMac and "/usr/bin/tar" or os.getenv("SystemRoot") .. "\\System32\\tar.exe"
    reaper.ExecProcess('"' .. tar .. '" -a -c -f "' .. daw .. '/song.zip" -C "' .. daw .. '/src" project.xml audio', 20000)
    os.rename(daw .. "/song.zip", daw .. "/Été.dawproject")
    check(reaper.rvf_ImportDAWproject(daw .. "/Été.dawproject") == 1, "DAWproject imported")
  end)
  step("check .dawproject", 1.5, function()
    check(reaper.CountMediaItems(0) == 2, "DAWproject: " .. reaper.CountTracks(0) .. " tracks, " .. reaper.CountMediaItems(0) .. " items")
    check(audioFile():find("voice.wav", 1, true) and reaper.file_exists(audioFile()), "DAWproject audio file found: " .. audioFile())
    check(openFile():find("_REAPER", 1, true) ~= nil, "DAWproject saved as a REAPER project: " .. openFile())
    reaper.Main_openProject("noprompt:" .. rpp)
    reaper.Main_OnCommand(40860, 0)   -- Close current project tab
  end)
  -- Project Bundle, aller et retour. macOS seulement : shot_mac.mm répond aux boîtes de dialogue
  if isMac then
    local src, send, pick = res .. "/bundle src", res .. "/bundle send", res .. "/pick_file"
    local zip = send .. "/Pièce été.zip"
    step("bundle: project", 1, function()
      reaper.RecursiveCreateDirectory(src, 0); reaper.RecursiveCreateDirectory(send, 0)
      reaper.Main_openProject("noprompt:" .. rpp)
      reaper.Main_SaveProjectEx(0, src .. "/Pièce été.rpp", 0)
      reaper.Main_openProject("noprompt:" .. src .. "/Pièce été.rpp")
    end)
    step("bundle: create", 1, function() put(pick, zip); run("BUNDLE") end)
    step("bundle: created", 4, function()
      local f = io.open(zip, "rb"); local size = f and f:seek("end") or 0; if f then f:close() end
      check(size > 1000, "project bundle written: " .. size .. " bytes")
      reaper.Main_openProject("noprompt:" .. rpp)
    end)
    step("bundle: load", 1, function() run("BUNDLE_LOAD") end)
    step("bundle: loaded", 6, function()
      os.remove(pick)
      check(openFile():find("/bundle send/", 1, true) ~= nil, "bundle opened: " .. openFile())
      check(reaper.CountTracks(0) == 4 and reaper.CountMediaItems(0) == 2, "bundle: 4 tracks, 2 items")
      check(audioFile():find("/bundle send/", 1, true) and reaper.file_exists(audioFile()), "bundle: its own audio file is used: " .. audioFile())
      local i, left = 0, {}
      while true do local d = reaper.EnumerateSubdirectories(send, i); if not d then break end
        if d:find("rvfBundle", 1, true) then left[#left + 1] = d end; i = i + 1 end
      check(#left == 0, "no work folder left " .. table.concat(left, ", "))
      -- Même projet venu de Windows : chemins relatifs avec « \ »
      local f = io.open(openFile(), "rb"); local text = f:read("a"); f:close()
      put(send .. "/Pièce été/win.rpp", (text:gsub('FILE "Media/', 'FILE "Media\\')))
      reaper.Main_openProject("noprompt:" .. send .. "/Pièce été/win.rpp")
    end)
    step("bundle from Windows", 2, function()
      check(reaper.file_exists(audioFile()), "bundle made on Windows: audio file found: " .. audioFile())
      reaper.Main_openProject("noprompt:" .. rpp)
    end)
  end
  step("remember windows", 2, function()
    reaper.Main_SaveProjectEx(0, rpp, 0)
  end)
else
  step("windows restored", 5, function()
    -- Pas l'éditeur (fermé par le Hub), ni Audio Connections (jamais rouverte au démarrage)
    local open = drawnWindows()
    for _, w in ipairs({ "Hub", "Arrange", "LeftZone", "MixConsole", "Transport", "Toolbar", "Settings", "Shapes", "Modulators" }) do
      check(open["rvfStudio_" .. w] ~= nil, "window reopened at startup: " .. w)
    end
    reaper.Main_openProject("noprompt:" .. rpp)
  end)
  step("project after restart", 2, function() check(reaper.CountTracks(0) == 4, "project opens after a restart") end)
  -- run_tests.ps1 photographie la fenêtre de REAPER quand ce fichier apparaît
  step("screenshot", 0.5, function() local f = io.open(res .. "/ready_for_screenshot", "w"); f:close() end)
  step("end", 5, function() end)
end
due = reaper.time_precise() + steps[1].delay
loop()
