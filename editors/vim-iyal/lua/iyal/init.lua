-- Native Neovim Lua colorscheme: Iyal Dark
local M = {}

M.palette = {
  bg       = "#12151C",
  bg_alt   = "#1A1F2B",
  fg       = "#E2E8F0",
  muted    = "#64748B",
  gutter   = "#4B5563",
  sel      = "#26334D",
  pink     = "#F472B6",
  purple   = "#C084FC",
  sky      = "#38BDF8",
  teal     = "#2DD4BF",
  blue     = "#60A5FA",
  amber    = "#F59E0B",
  gold     = "#FBBF24",
  lime     = "#A3E635",
  rose     = "#FB7185",
  slate    = "#94A3B8",
}

function M.setup()
  vim.cmd("hi clear")
  if vim.fn.exists("syntax_on") == 1 then
    vim.cmd("syntax reset")
  end
  vim.o.termguicolors = true
  vim.o.background = "dark"
  vim.g.colors_name = "iyal-nvim"

  local p = M.palette
  local set = function(group, opts)
    vim.api.nvim_set_hl(0, group, opts)
  end

  set("Normal",       { fg = p.fg, bg = p.bg })
  set("LineNr",       { fg = p.gutter, bg = p.bg })
  set("CursorLine",   { bg = p.bg_alt })
  set("CursorLineNr", { fg = p.amber, bold = true })
  set("Visual",       { bg = p.sel })
  set("Search",       { fg = p.bg, bg = p.amber })

  set("Comment",      { fg = p.muted, italic = true })
  set("String",       { fg = p.lime })
  set("Character",    { fg = p.lime })
  set("SpecialChar",  { fg = p.gold })
  set("Number",       { fg = p.gold })
  set("Float",        { fg = p.gold })
  set("Boolean",      { fg = p.gold, bold = true })

  set("Conditional",  { fg = p.pink, bold = true })
  set("Keyword",      { fg = p.purple })
  set("Include",      { fg = p.sky, bold = true })
  set("StorageClass", { fg = p.purple })
  set("Type",         { fg = p.teal })
  set("Function",     { fg = p.blue })
  set("Special",      { fg = p.amber, bold = true })
  set("Operator",     { fg = p.slate })
  set("Identifier",   { fg = p.fg })
  set("Delimiter",    { fg = p.slate })

  -- Iyal-specific & .iyaleffi highlight links
  set("iyalCondMarker",  { fg = p.amber, bold = true })
  set("iyalDollarLib",   { fg = p.sky, bold = true })
  set("iyalThis",        { fg = p.rose, italic = true })
  set("iyalAttribute",   { fg = p.teal, bold = true })
  set("iyalBuiltin",     { fg = p.sky })
  set("iyalMacro",       { fg = p.sky })
  set("iyaleffiAlias",   { fg = p.blue })
  set("iyaleffiCFunc",   { fg = p.sky })
  set("iyaleffiAttr",    { fg = p.teal, bold = true })
end

return M
