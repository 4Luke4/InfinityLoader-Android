-- M_b.lua: wraps engine natives and counts calls. Part of the ADR-0009 `M_*.lua` test set (see README.md); Lua 5.2, no dependency.
-- shared snippet (pasted at the top of every test file): a marker whose text is built lazily, so the probe sees the
-- state at the time it looks (frame 150), not only at load time
eeex_parts = eeex_parts or {}
eeex_counts = eeex_counts or {}
if type(eeex_probe_marker) ~= 'table' then
  eeex_probe_marker = setmetatable({}, {__tostring = function()
    local c = {}
    for k, v in pairs(eeex_counts) do c[#c + 1] = k .. '=' .. v end
    table.sort(c)
    return table.concat(eeex_parts, ' ; ') .. ' || calls: ' .. table.concat(c, ',')
  end})
end
eeex_parts[#eeex_parts + 1] = 'B ran'
-- wrap some engine natives that the engine's own UI Lua may call through the global table, and count the calls
for _, n in ipairs({'Infinity_GetClockTicks', 'Infinity_GetFrameCounter', 'Infinity_GetGameTicks', 'Infinity_GetMousePosition',
                    'Infinity_GetScreenSize', 'Infinity_GetCurrentScreenName', 'Infinity_GetOption', 'Infinity_IsMenuOnStack',
                    'Infinity_GetINIValue', 'Infinity_FetchString'}) do
  local f = _G[n]
  if type(f) == 'function' then
    eeex_counts[n:gsub('^Infinity_', '')] = 0
    _G[n] = function(...) local k = n:gsub('^Infinity_', ''); eeex_counts[k] = eeex_counts[k] + 1; return f(...) end
  end
end
