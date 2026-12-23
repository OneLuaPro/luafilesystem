#!/usr/bin/env lua5.1

-- Tests of lfs.dir. Run it in a directory where files can be created.

local lfs = require"lfs"
local is_windows = package.config:sub(1,1) == "\\"
local sep = is_windows and "\\" or "/"
local base = lfs.currentdir()..sep.."lfs_dir_test"

-- returns the sorted names in a directory without "." and ".."
local function list (path)
  local names = {}
  for name in lfs.dir(path) do
    if name ~= "." and name ~= ".." then names[#names + 1] = name end
  end
  table.sort(names)
  return table.concat(names, " ")
end

local function create (path)
  local file = io.open(path, "w")
  if file then file:close() end
  return file ~= nil
end

local function remove_tree (path)
  if lfs.attributes(path, "mode") ~= "directory" then return end
  local names = {}
  for name in lfs.dir(path) do names[#names + 1] = name end
  for _, name in ipairs(names) do
    local entry = path..sep..name
    if name ~= "." and name ~= ".." then
      if lfs.attributes(entry, "mode") == "directory" then
        remove_tree(entry)
      else
        os.remove(entry)
      end
    end
  end
  lfs.rmdir(path)
end

local passed, failed, skipped = 0, 0, 0

-- A test returns the reason if it cannot run here.
local function test (name, body)
  remove_tree(base)             -- left over from an interrupted run
  assert(lfs.mkdir(base))
  local ok, reason = pcall(body)
  remove_tree(base)
  local result = "ok"
  if not ok then
    failed = failed + 1
    result = "FAILED: "..tostring(reason)
  elseif reason then
    skipped = skipped + 1
    result = "skipped: "..reason
  else
    passed = passed + 1
  end
  print(name..": "..result)
end

local function assert_error (pattern, ...)
  local ok, err = pcall(...)
  assert(not ok, "no error")
  assert(err:find(pattern), "wrong error message: "..err)
end

test("lists all entries", function ()
  assert(create(base..sep.."a"))
  assert(create(base..sep.."b"))
  assert(lfs.mkdir(base..sep.."c"))
  assert(list(base) == "a b c")
  assert(list(base..sep) == "a b c")
  assert(list(base..sep.."c") == "")
end)

test("missing directory raises an error", function ()
  assert_error("^cannot open .*nope: ", lfs.dir, base..sep.."nope")
  assert_error("^cannot open ", lfs.dir, "")
end)

test("file instead of directory raises an error", function ()
  assert(create(base..sep.."file"))
  assert_error("^cannot open .*file: ", lfs.dir, base..sep.."file")
end)

test("long file name with umlauts", function ()
  -- 130 characters, 260 bytes in UTF-8
  local name = ("\195\164"):rep(130)
  if not is_windows then return "Windows only" end
  if not create(base..sep..name) then return "code page is not UTF-8" end
  assert(create(base..sep.."a"))
  assert(list(base) == "a "..name)
end)

test("close needs the directory object", function ()
  local _, dir = lfs.dir(base)
  assert(not pcall(dir.close))
  assert(not pcall(dir.close, io.stdout))
  dir:close()
  dir:close()
  assert_error("closed directory", dir.next, dir)
end)

test("open directories are released", function ()
  for _ = 1, 100 do lfs.dir(base) end
  collectgarbage()
  collectgarbage()
  assert(lfs.rmdir(base))
end)

test("path with more than 260 characters", function ()
  local path = is_windows and "\\\\?\\"..base or base
  for _ = 1, 3 do
    path = path..sep..("d"):rep(100)
    assert(lfs.mkdir(path))
  end
  local ok = create(path..sep.."file")
  local _, names = pcall(list, path)
  os.remove(path..sep.."file")
  for _ = 1, 3 do
    assert(lfs.rmdir(path))
    path = path:match("^(.*)"..sep)
  end
  assert(ok)
  assert(names == "file", names)
end)

print(("%d passed, %d failed, %d skipped"):format(passed, failed, skipped))
os.exit(failed == 0 and 0 or 1)
