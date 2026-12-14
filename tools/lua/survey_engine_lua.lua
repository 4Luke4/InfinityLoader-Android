-- SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
--
-- survey_engine_lua.lua - lists what Lua code can reach inside the Enhanced Edition engine (ADR-0009).
--
-- WHAT IT IS
--   A read-only diagnostic. It lists names and types of the engine's Lua globals, its tolua class
--   bindings, the registry and the base libraries, classifies global functions as Lua or native (C) with
--   debug.getinfo, and reports whether loadfile can read a file. It calls nothing from the game's
--   bindings and executes no file it reads. Results leave the process through the engine's own
--   Infinity_Log (lines starting "SV|"), a few per frame so Android's log-rate limiter keeps them.
--
-- HOW IT WAS RUN (device test of 2026-12-14; see ADR-0008 facts 20-23 for the mechanism)
--   1. In the game's settings script <files>/Baldur.lua (where <files> is
--      /sdcard/Android/data/<package>/files) add the line
--        SetPrivateProfileString('Program Options','Cucumber','1')
--      This enables the engine's "Cucumber" test mode. BACK UP Baldur.lua FIRST and restore it afterwards:
--      the game rewrites that file.
--   2. Copy this file to <files>/tests/cucumber.lua. The engine runs it at start-up (when the environment
--      variable CUCUMBER_TEST_ROOT is not set).
--   3. Start the game, wait about 100 s, collect `adb logcat` and keep the "SV|" lines (each appears under
--      two log tags). Then restore Baldur.lua and delete tests/.
--   Nothing here needs the EEex-Android module: it only needs a game that honours the ini key.
--
-- Lua 5.2 only (the engine's version, ADR-0008). No dependency outside the base libraries.
--
-- Temporary device survey (not part of any repository): what can Lua run by the engine's Cucumber mode reach?
-- Read-only: lists names and types, calls nothing from the game's bindings. Output goes through Infinity_Log ("SV|" prefix).
local queue = {}
local function emit(s)
  s = tostring(s)
  while #s > 0 do queue[#queue + 1] = 'SV|' .. s:sub(1, 650); s = s:sub(651) end
end
local function skeys(t)
  local r = {}
  for k in pairs(t) do r[#r + 1] = tostring(k) end
  table.sort(r)
  return r
end
local suspect_rx = {'[Mm]em', 'Peek', 'Poke', 'Ptr', 'Pointer', 'Addr', 'Alloc', 'Malloc', 'Free', 'Raw', 'Buffer',
  'Exec', 'Hook', 'Eval', 'Cast', 'Call', 'Load', 'Read', 'Write', 'File', 'Dll', 'Lib', 'Sys', 'Shell'}
local function suspicious(name)
  for _, p in ipairs(suspect_rx) do if name:find(p) then return true end end
  return false
end

local function survey()
  local std = {_G = 1, string = 1, table = 1, math = 1, bit32 = 1, debug = 1, coroutine = 1, io = 1, os = 1, package = 1}
  emit('BEGIN ' .. _VERSION .. ' contentPath=' .. tostring(contentPath))
  -- A. globals by type
  local bytype = {}
  for k, v in pairs(_G) do
    local ty = type(v)
    bytype[ty] = bytype[ty] or {}
    table.insert(bytype[ty], tostring(k))
  end
  for ty, names in pairs(bytype) do
    table.sort(names)
    emit('A ' .. ty .. ' (' .. #names .. '): ' .. table.concat(names, ','))
  end
  -- B. standard-looking tables
  for _, n in ipairs({'string', 'table', 'math', 'bit32', 'debug', 'coroutine', 'package', 'io', 'os', 'tolua'}) do
    if type(_G[n]) == 'table' then emit('B ' .. n .. ': ' .. table.concat(skeys(_G[n]), ',')) end
  end
  -- C. other global tables (engine/game tables)
  for _, k in ipairs(skeys(_G)) do
    local v = _G[k]
    if type(v) == 'table' and not std[k] and k ~= 'tolua' then
      local ks = skeys(v)
      emit('C ' .. k .. '{' .. #ks .. '}: ' .. table.concat(ks, ','):sub(1, 600))
    end
  end
  -- D. base-library capabilities relevant to code/file access (types only; nothing is called)
  local caps = {}
  for _, n in ipairs({'load', 'loadstring', 'loadfile', 'dofile', 'require', 'rawget', 'rawset', 'setmetatable',
      'getmetatable', 'collectgarbage', 'pcall', 'xpcall', 'print', 'select'}) do
    caps[#caps + 1] = n .. '=' .. type(_G[n])
  end
  emit('D base: ' .. table.concat(caps, ' '))
  emit('D string.dump=' .. type(string.dump) .. ' load(binary allowed)=' .. tostring(pcall(load, string.dump(function() end), 'x', 'b')))
  -- Can loadfile read a file outside the app? Only the parse result is reported, nothing is executed.
  for _, path in ipairs({'/system/etc/hosts', contentPath .. '../Baldur.lua', '/sdcard/Documents/IcewindDale/nonexistent'}) do
    local f, err = loadfile(path)
    emit('D loadfile(' .. path .. ') -> ' .. (f and 'FUNCTION' or tostring(err):sub(1, 90)))
  end
  -- E. registry (where tolua keeps the bound classes)
  local reg = debug.getregistry()
  local classes, others = {}, {}
  for k, v in pairs(reg) do
    if type(k) == 'string' and type(v) == 'table' then classes[#classes + 1] = k else others[#others + 1] = type(k) .. ':' .. tostring(k) .. '=' .. type(v) end
  end
  table.sort(classes); table.sort(others)
  emit('E registry tables with string keys (' .. #classes .. '): ' .. table.concat(classes, ','))
  emit('E registry other entries (' .. #others .. '): ' .. table.concat(others, ','):sub(1, 600))
  -- F. suspicious names anywhere: globals, global tables, registry class tables (first level only)
  local hits = {}
  local function scan(prefix, t)
    for k, v in pairs(t) do
      if type(k) == 'string' and suspicious(k) then hits[#hits + 1] = prefix .. k .. ':' .. type(v) end
    end
  end
  scan('_G.', _G)
  for k, v in pairs(_G) do if type(v) == 'table' and not std[k] and k ~= 'package' then scan(k .. '.', v) end end
  for _, k in ipairs(classes) do scan('reg:' .. k .. '.', reg[k]) end
  table.sort(hits)
  emit('F suspicious name hits (' .. #hits .. '):')
  local line = {}
  for _, h in ipairs(hits) do
    line[#line + 1] = h
    if #table.concat(line, ' ') > 560 then emit('F ' .. table.concat(line, ' ')); line = {} end
  end
  if #line > 0 then emit('F ' .. table.concat(line, ' ')) end
  -- G. size of the class space: number of fields per class (to spot huge or odd ones)
  local sizes = {}
  for _, k in ipairs(classes) do local n = 0 for _ in pairs(reg[k]) do n = n + 1 end sizes[#sizes + 1] = k .. '=' .. n end
  emit('G class field counts: ' .. table.concat(sizes, ' '))
  -- H. which global functions are Lua and which are native (C)? debug.getinfo(f, 'S') says: what = 'Lua' | 'C' | 'main'.
  local nlua, nc, csrc = 0, 0, {}
  local cnames, sources = {}, {}
  for _, k in ipairs(skeys(_G)) do
    local v = _G[k]
    if type(v) == 'function' then
      local info = debug.getinfo(v, 'S')
      if info.what == 'C' then nc = nc + 1; cnames[#cnames + 1] = k
      else nlua = nlua + 1; sources[info.source] = (sources[info.source] or 0) + 1 end
    end
  end
  emit('H global functions: Lua=' .. nlua .. ' C=' .. nc)
  emit('H C functions (' .. #cnames .. '): ' .. table.concat(cnames, ','))
  local srcs = {}
  for src, n in pairs(sources) do srcs[#srcs + 1] = src .. '=' .. n end
  table.sort(srcs)
  emit('H Lua function sources (' .. #srcs .. '): ' .. table.concat(srcs, ' '):sub(1, 1800))
  emit('END queued=' .. #queue)
end

ticks, sent = 0, 0
function log() end
function tick_cucumber()
  ticks = ticks + 1
  if ticks == 60 then
    local ok, err = pcall(survey)
    if not ok then emit('ERROR ' .. tostring(err)) end
  end
  -- drain: one line every 3rd frame so the device's log-rate limiter does not drop them
  if ticks > 60 and ticks % 3 == 0 and sent < #queue and type(Infinity_Log) == 'function' then
    sent = sent + 1
    Infinity_Log(queue[sent])
  end
end
eeex_probe_marker = 'survey file loaded'
