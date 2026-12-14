-- M_a.lua: environment report. Part of the ADR-0009 `M_*.lua` test set (see README.md); Lua 5.2, no dependency.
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
local function t(n) return n .. '=' .. type(_G[n]) end
eeex_parts[#eeex_parts + 1] = 'A ran env: ' .. table.concat({t('Infinity_Log'), t('Infinity_DoFile'), t('game'), t('worldScreen'), t('tolua'),
  t('CLUAConsole'), t('io'), t('os'), t('package'), t('require'), t('coroutine'), t('bit32'), t('debug'), t('loadfile'), t('tick_cucumber')}, ' ')
