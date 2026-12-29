-- rvfCubaseLayout : mesure du temps de dessin (15 s à l'arrêt, puis 15 s en lecture).
-- Ne modifie pas le projet. Ne pas toucher la souris ni le clavier pendant la mesure.
-- Rapport : <ressources REAPER>/rvf_perf/<date>_stopped.txt et <date>_playing.txt
local SECONDS, SETTLE = 15, 2

if not reaper.rvf_PerfReset or not reaper.rvf_PerfReport then
  reaper.MB("rvfCubaseLayout is not loaded.", "rvf Perf Measure", 0) return
end
if reaper.CountTracks(0) == 0 then
  reaper.MB("Open a project first.", "rvf Perf Measure", 0) return
end

local dir = reaper.GetResourcePath() .. "/rvf_perf"
reaper.RecursiveCreateDirectory(dir, 0)
local base = dir .. "/" .. os.date("%Y-%m-%d_%H%M%S")
local startedByUs = false

local function context(path, label)
  local f = io.open(path, "a")
  if not f then return end
  local s, e = reaper.GetSet_ArrangeView2(0, false, 0, 0)
  local visible, items = 0, reaper.CountMediaItems(0)
  for i = 0, reaper.CountTracks(0) - 1 do
    if reaper.GetMediaTrackInfo_Value(reaper.GetTrack(0, i), "I_TCPH") > 0 then visible = visible + 1 end
  end
  f:write(string.format("context\t%s\ttracks %d\tshown %d\titems %d\tview %.3f-%.3f\tcursor %.3f\tzoom %.4f\tseconds %d\n",
    label, reaper.CountTracks(0), visible, items, s, e, reaper.GetCursorPosition(), reaper.GetHZoomLevel(), SECONDS))
  f:close()
end

local function wait(sec, fn)
  local t = reaper.time_precise() + sec
  local function loop()
    if reaper.time_precise() < t then reaper.defer(loop) else fn() end
  end
  loop()
end

local function measure(label, fn)
  wait(SETTLE, function()
    reaper.rvf_PerfReset()
    wait(SECONDS, function()
      local path = base .. "_" .. label .. ".txt"
      reaper.rvf_PerfReport(path)
      context(path, label)
      fn()
    end)
  end)
end

reaper.atexit(function() if startedByUs then reaper.OnStopButton() end end)

if reaper.GetPlayState() ~= 0 then reaper.OnStopButton() end
measure("stopped", function()
  startedByUs = true
  reaper.OnPlayButton()
  measure("playing", function()
    reaper.OnStopButton()
    startedByUs = false
    reaper.MB("Done. Reports saved in:\n" .. dir, "rvf Perf Measure", 0)
  end)
end)
