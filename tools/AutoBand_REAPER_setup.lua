-- AutoBand: prepara un progetto REAPER con chitarra + AutoBand e tre strumenti virtuali
-- (batteria sul canale MIDI 10, basso sul 2, piano sul 3).
-- Uso: Actions > Show action list > New action > Load ReaScript... e poi Run.

local r = reaper

-- cerca tra gli strumenti installati quello che corrisponde meglio a una lista di nomi
local function findInstrument (patterns)
  local best, bestScore = nil, 0
  local i = 0
  while true do
    local ok, name = r.EnumInstalledFX (i)
    if not ok then break end
    local ln = name:lower ()
    local isInstrument = ln:find ("vsti:", 1, true) or ln:find ("vst3i:", 1, true) or ln:find ("clapi:", 1, true)
    if isInstrument and not ln:find ("autoband", 1, true) then
      for p, pat in ipairs (patterns) do
        if ln:find (pat, 1, true) then
          local score = (#patterns - p + 1) * 10 + (ln:find ("vst3i:", 1, true) and 1 or 0)
          if score > bestScore then best, bestScore = name, score end
          break
        end
      end
    end
    i = i + 1
  end
  return best
end

local drumNames = { "superior drummer", "ezdrummer", "addictive drums", "ssd5", "steven slate drums",
                    "bfd", "mt-powerdrumkit", "mt power", "sitala", "drum kit", "drums", "drum" }
local bassNames = { "modo bass", "trilian", "ample bass", "ezbass", "scarbee", "electric bass",
                    "bass guitar", "bass" }
local keysNames = { "keyscape", "lounge lizard", "pianoteq", "mr. ray", "mrray", "rhodes",
                    "electric piano", "e-piano", "epiano", "wurli", "piano", "keys" }

local function setParamByName (track, fx, wanted, value)
  for p = 0, r.TrackFX_GetNumParams (track, fx) - 1 do
    local _, pname = r.TrackFX_GetParamName (track, fx, p, "")
    if pname:lower () == wanted:lower () then
      r.TrackFX_SetParamNormalized (track, fx, p, value)
      return true
    end
  end
  return false
end

r.Undo_BeginBlock ()
r.PreventUIRefresh (1)

local function newTrack (name)
  local idx = r.CountTracks (0)
  r.InsertTrackAtIndex (idx, true)
  local tr = r.GetTrack (0, idx)
  r.GetSetMediaTrackInfo_String (tr, "P_NAME", name, true)
  return tr
end

-- 1) traccia della chitarra con AutoBand
local band = newTrack ("Chitarra + AutoBand")
r.SetMediaTrackInfo_Value (band, "I_RECINPUT", 0)   -- ingresso mono 1 della scheda audio
r.SetMediaTrackInfo_Value (band, "I_RECARM", 1)
r.SetMediaTrackInfo_Value (band, "I_RECMON", 1)
local abFx = r.TrackFX_AddByName (band, "AutoBand", false, -1)
local report = {}
if abFx < 0 then
  report[#report + 1] = "ATTENZIONE: AutoBand non trovato tra i plugin.\nCopia AutoBand.vst3 in C:\\Program Files\\Common Files\\VST3, riavvia REAPER e rilancia lo script."
else
  setParamByName (band, abFx, "Modo", 1.0)                -- La band ti segue
  setParamByName (band, abFx, "Suono interno", 0.0)       -- suonano i tuoi strumenti
  setParamByName (band, abFx, "Senti l'ingresso", 1.0)    -- senti la chitarra
  setParamByName (band, abFx, "Segui la DAW", 1.0)
  report[#report + 1] = "AutoBand: OK (modo 'La band ti segue', suono interno spento)"
end

-- 2) tre tracce strumento che ricevono il MIDI di AutoBand, ciascuna sul suo canale
local function instrumentTrack (name, patterns, midiChan)
  local tr = newTrack (name)
  local inst = findInstrument (patterns)
  local fxName = inst or "ReaSynth"
  r.TrackFX_AddByName (tr, fxName, false, -1)
  local s = r.CreateTrackSend (band, tr)
  r.SetTrackSendInfo_Value (band, 0, s, "I_SRCCHAN", -1)        -- solo MIDI, niente audio
  r.SetTrackSendInfo_Value (band, 0, s, "I_MIDIFLAGS", midiChan) -- dal canale midiChan, verso tutti
  report[#report + 1] = name .. ": " .. (inst or "ReaSynth (nessuno strumento adatto trovato)")
  return tr
end

instrumentTrack ("Batteria", drumNames, 10)
instrumentTrack ("Basso", bassNames, 2)
instrumentTrack ("Piano", keysNames, 3)

r.SetCurrentBPM (0, 100, true)

r.PreventUIRefresh (-1)
r.TrackList_AdjustWindows (false)
r.Undo_EndBlock ("AutoBand: crea progetto", -1)

r.ShowMessageBox (table.concat (report, "\n") ..
  "\n\nPremi Play: la band parte con il trasporto di REAPER.\nPer cambiare uno strumento, apri gli FX della sua traccia.\nSalva il progetto con Ctrl+S.",
  "AutoBand", 0)
