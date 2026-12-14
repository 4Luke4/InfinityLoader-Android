-- M_err1.lua: RUNTIME ERROR on purpose (expect a blocking dialog). Part of the ADR-0009 `M_*.lua` test set (see README.md); Lua 5.2, no dependency.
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
eeex_parts[#eeex_parts + 1] = 'err1 started'
error('eeex runtime boom')
