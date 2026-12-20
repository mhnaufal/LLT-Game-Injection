-- LLT tap, RX-6 experiment: pull subtitle/dialogue text out of a UE4 game with no OCR.
--
-- Measured in the first run (2026-11-06): the poll produced every dialogue line, the UMG SetText UFunction hook produced
-- none across 18 s of subtitles and only ever fired on Blueprint-authored menu widgets, duplicating the poll. So the
-- poll is the mechanism and the hook is kept behind USE_HOOKS as the record of that negative result.
--
-- The first version re-ran FindAllOf on every tick, which measured ~50 ms per pass. This version enumerates once and then
-- tracks widgets: NotifyOnNewObject appends the ones built later, a rescan every RESCAN_MS is the safety net, and dead
-- widgets are pruned. Each capture is labelled with its owning widget so speaker and caption can be paired.

local MOD_NAME    = "LLTTap"
local LOG_NAME    = "tap.log"
local POLL_MS     = 100     -- 10 Hz: faster than any subtitle change, and the poll itself is cheaper than the delay
local RESCAN_MS   = 30000   -- FindAllOf safety net; the cache does the work between rescans
local USE_HOOKS   = false   -- measured dead on UE4 input (RX-6): 0 calls across 18 s of subtitles
local MAX_LINES   = 20000
local MIN_LEN     = 2       -- single characters are almost always HUD noise ("0", "-")
local MAX_LEN     = 4000    -- a single widget this big is not a subtitle; log it once as a marker instead
-- Both classes, because UMG text is not always a plain TextBlock: UE5's CommonUI subtitles and plenty of UE4 dialogue
-- widgets are RichTextBlock, and NotifyOnNewObject takes inheritance into account so a subclass is caught either way.
local WIDGET_CLASSES = { "TextBlock", "RichTextBlock" }

local lines_written = 0
local hook_calls    = 0
local poll_ticks    = 0
local tick_ms_total = 0
local invisible     = 0     -- widgets skipped because they are not on screen; proves the filter is doing work
local vis_supported = nil   -- nil = not probed yet, false = IsVisible not exposed by this build
local speakers      = {}    -- parent panel -> speaker learned there; the panel is the pairing key, never the full label
local dialogue      = {}    -- parent panel -> true once it produced a second caption under the same speaker
local last_poll     = {}    -- key: object full name -> last text seen, so repeats are not logged
local log_file      = nil

-- Widgets are discovered once and then tracked, because FindAllOf is a full pass over the object array (~50 ms measured
-- on Last Train Home at 3882 UClass instances). NotifyOnNewObject appends widgets built later -- menus, dialogue boxes
-- created on demand -- so the cache does not go stale without a rescan.
local widgets     = {}
local known       = {}  -- key: object full name, so a rescan does not append the same widget again
local last_rescan = 0

-- The mod's own folder, so the log lands beside the script no matter what the game's working directory is.
local function script_dir()
    local src = debug.getinfo(1, "S").source
    local path = src:match("^@(.*)$") or src
    return path:match("^(.*)[/\\][^/\\]-$") or "."
end

local function open_log()
    if log_file then return log_file end
    local dir = script_dir()
    local path = dir .. "\\" .. LOG_NAME
    log_file = io.open(path, "a")
    if not log_file then
        print(string.format("[%s] could not open %s\n", MOD_NAME, path))
    end
    return log_file
end

local function emit(source, owner, text)
    if lines_written >= MAX_LINES then return end
    lines_written = lines_written + 1

    local stamp = os.date("%H:%M:%S")
    local line  = string.format("%s %s %-22s %s", stamp, source, owner or "-", text)
    local f     = open_log()
    if f then
        f:write(line, "\n")
        f:flush()
    end
    print(string.format("[%s] %s\n", MOD_NAME, line))
end

-- FText -> Lua string, tolerating whatever the binding hands back. Wrapped in pcall because a stale object pointer
-- throws rather than returning nil, and one bad widget must not kill the poll loop.
local function to_lua_string(value)
    if value == nil then return nil end
    if type(value) == "string" then return value end

    local ok, fstring = pcall(function() return value:ToString() end)
    if not ok or fstring == nil then return nil end
    if type(fstring) == "string" then return fstring end

    local ok2, plain = pcall(function() return fstring:ToString() end)
    if ok2 and type(plain) == "string" then return plain end
    return nil
end

local function worth_logging(text)
    if text == nil then return false end
    local len = #text
    return len >= MIN_LEN and len <= MAX_LEN
end

-- Last component of a full name, so the log stays readable: /Game/UI/WBP_Subtitle_C_2147482134 -> WBP_Subtitle_C_2147482134
local function short_name(object)
    if object == nil then return nil end
    local ok, full = pcall(function() return object:GetFullName() end)
    if not ok or type(full) ~= "string" then return nil end
    return full:match("([^%./:]+)$") or full
end

local function hook_set_text(Context, InText)
    hook_calls = hook_calls + 1
    local text = to_lua_string(InText and InText:get() or nil)
    if worth_logging(text) then
        local ok, owner = pcall(function() return Context:get():GetOuter() end)
        emit("HOOK", ok and short_name(owner) or nil, text)
    end
end

-- Visibility is what separates a subtitle from the preloaded UI: the game builds every menu widget up front, so without
-- this the first tick reads the entire credits roll out of memory. A build that does not expose IsVisible keeps the old
-- behaviour (read everything) rather than silently producing nothing.
local function is_visible(widget)
    local ok, visible = pcall(function() return widget:IsVisible() end)
    if not ok then
        if vis_supported == nil then vis_supported = false end
        return true
    end
    if vis_supported == nil then vis_supported = true end
    return visible ~= false
end

-- The pairing key and the display label are different things. Grouping has to use the *parent panel* alone: the label
-- includes the widget's own name, so "LabelBox/SpeakerNameLabel" and "LabelBox/SubtitleLabel" would never share a group.
local function widget_parts(widget)
    local panel = nil
    local own   = short_name(widget)

    local ok, parent = pcall(function() return widget:GetParent() end)
    if ok and parent ~= nil then panel = short_name(parent) end

    if panel == nil then
        local ok_outer, outer = pcall(function() return widget:GetOuter() end)
        if ok_outer then panel = short_name(outer) end
    end

    return panel, own
end

-- The tap runs under UE4SS, whose own Live View and object dumper put real, visible UMG widgets on screen. They are
-- not the game's text and must never reach the translator. Matched on the widget's own name as well as the panel, because
-- the Live View rows sit under ordinary-looking panels (VerticalBox/UObjectName, CanvasPanel_6/TxtText).
local NOISE_WIDGETS = { UObjectName = true, FunctionName = true, TxtText = true }

local function is_noise(label)
    if label == nil then return false end
    if label:find("Debug", 1, true) then return true end
    local own = label:match("([^/]+)$")
    return own ~= nil and NOISE_WIDGETS[own] == true
end

-- A speaker plate is a short text with no sentence punctuation: "Captain Langer" yes, "The Great War is over…" no.
-- ASCII punctuation only, because a Lua character class cannot match a multi-byte ellipsis as one character.
local function looks_like_speaker(text)
    if #text > 40 then return false end
    if text:find("[%.!%?]$") then return false end
    local _, words = text:gsub("%S+", "")
    return words <= 4
end

local function remember(found)
    if found == nil then return end
    for _, widget in ipairs(found) do
        local ok, full = pcall(function() return widget:GetFullName() end)
        local key = (ok and type(full) == "string") and full or nil
        if key == nil or known[key] == nil then
            if key ~= nil then known[key] = true end
            widgets[#widgets + 1] = widget
        end
    end
end

local function rescan(now_seconds)
    last_rescan = now_seconds
    for _, class_name in ipairs(WIDGET_CLASSES) do
        local ok, found = pcall(function() return FindAllOf(class_name) end)
        if ok then remember(found) end
    end

    -- Compact: a widget destroyed by a level change stays in the cache as a dead pointer, and every tick would pay to
    -- ask it whether it is still alive.
    local alive = {}
    for i = 1, #widgets do
        local widget = widgets[i]
        local ok_valid, valid = pcall(function() return widget:IsValid() end)
        if ok_valid and valid then alive[#alive + 1] = widget end
    end
    widgets = alive
end

local function poll()
    poll_ticks = poll_ticks + 1
    local started = os.clock()
    local now_seconds = os.time()

    if last_rescan == 0 or (now_seconds - last_rescan) * 1000 >= RESCAN_MS then
        rescan(now_seconds)
    end

    -- Phase 1: collect everything that changed this tick, grouped by panel. Order within a panel is not known until the
    -- whole tick is in hand, and the speaker plate is often visited *after* the caption it belongs to.
    local batch = {}

    for i = 1, #widgets do
        local widget = widgets[i]
        -- Validity first: a widget destroyed by a level change is still in the cache, and reading it is a hard crash.
        local ok_valid, valid = pcall(function() return widget:IsValid() end)
        if ok_valid and valid then
            if not is_visible(widget) then
                invisible = invisible + 1
            else
                local ok, text = pcall(function()
                    return to_lua_string(widget:GetText())
                end)
                if ok and worth_logging(text) then
                    local key = nil
                    local ok_name, full = pcall(function() return widget:GetFullName() end)
                    if ok_name and type(full) == "string" then key = full end

                    if key == nil or last_poll[key] ~= text then
                        if key ~= nil then last_poll[key] = text end
                        local panel, own = widget_parts(widget)
                        if not is_noise(own) and not is_noise(panel) then
                            local group = panel or "-"
                            batch[group] = batch[group] or {}
                            batch[group][#batch[group] + 1] = { own = own, text = text }
                        end
                    end
                end
            end
        end
    end

    -- Phase 2: a panel is a dialogue box only when exactly two of its texts changed in this tick and exactly one of them
    -- is short and unpunctuated. That is what a name plate plus a caption looks like. The looser rule (any short text in
    -- a panel that also had a long one) turned the options screen into "[Text Language] Audio Language" for 150 rows,
    -- because one panel holds a whole list.
    for panel, entries in pairs(batch) do
        local short_index, short_count, long_count = nil, 0, 0
        for i = 1, #entries do
            if looks_like_speaker(entries[i].text) then
                short_count = short_count + 1
                if short_index == nil then short_index = i end
            else
                long_count = long_count + 1
            end
        end

        local is_pair = #entries == 2 and short_count == 1 and long_count == 1
        if is_pair then speakers[panel] = entries[short_index].text end
        local speaker = speakers[panel]

        -- Promotion, and the only thing that actually tells a dialogue box from a credits row: a *second* caption appears
        -- while the speaker plate stays put. One look at the shape (short + long) is not enough, because a credit row is
        -- short title plus long name list, and a save row is short label plus long date. Those never send a second line.
        if not is_pair and speaker ~= nil and long_count == #entries and dialogue[panel] ~= true then
            dialogue[panel] = true
            emit("DIALOGUE", panel, "confirmed as a dialogue box, speaker: " .. speaker)
        end
        local known = dialogue[panel] == true

        for i = 1, #entries do
            local entry = entries[i]
            local label = panel .. "/" .. (entry.own or "?")
            if is_pair and i == short_index then
                emit("SPEAKER", label, entry.text)
            elseif known and speaker ~= nil and not looks_like_speaker(entry.text) and speaker ~= entry.text then
                emit("LINE", label, "[" .. speaker .. "] " .. entry.text)
            else
                emit("TEXT", label, entry.text)
            end
        end
    end

    tick_ms_total = tick_ms_total + (os.clock() - started) * 1000
end

print(string.format("[%s] starting: %d ms poll over a cached widget list, log at %s\\%s\n",
    MOD_NAME, POLL_MS, script_dir(), LOG_NAME))

if USE_HOOKS then
    -- Kept because it is one line and documents the negative result: UE4's native text writes never reach it.
    RegisterHook("/Script/UMG.TextBlock:SetText", hook_set_text)
    RegisterHook("/Script/UMG.RichTextBlock:SetText", hook_set_text)
end

NotifyOnNewObject("/Script/UMG.TextBlock", function(NewWidget)
    remember({ NewWidget })
end)

NotifyOnNewObject("/Script/UMG.RichTextBlock", function(NewWidget)
    remember({ NewWidget })
end)

LoopInGameThreadWithDelay(POLL_MS, poll)

-- One heartbeat a minute: hook_calls, the cache size, the measured cost per tick, and whether the visibility filter is
-- available at all ("unprobed" means no tick has completed yet).
LoopInGameThreadWithDelay(60000, function()
    local avg = poll_ticks > 0 and (tick_ms_total / poll_ticks) or 0
    local vis = (vis_supported == nil and "unprobed") or (vis_supported and "on") or "unsupported"
    emit("STAT", nil, string.format("hook_calls=%d poll_ticks=%d widgets=%d avg_tick_ms=%.1f lines=%d vis=%s skipped_invisible=%d",
        hook_calls, poll_ticks, #widgets, avg, lines_written, vis, invisible))
end)
