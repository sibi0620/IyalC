# Iyal Standard Library Reference (`std/`)

The Iyal standard library provides 24 pure-Iyal modules plus [`std/effi.iyaleffi`](../std/effi.iyaleffi), covering console & file I/O, UTF-8 string utilities, arenas/pools, generic containers, sorting/searching, encoding/hashing (Hex, Base64, CRC32, SHA-256), logging, math/SIMD helpers, atomics, high-resolution timers, paths, OS/syscalls, non-blocking sockets, an epoll/poll `Reactor`, HTTP/JSON, and threads/channels.

All public functions and methods follow **camelCase** naming.

---

## Quick Module Index

| Module | Import (`seku ...`) | Core Exports |
|---|---|---|
| [`std/io.iyal`](../std/io.iyal) | `seku io { ... }` | `achidu`, `achiduVari`, `achiduEn`, `achiduThasam`, `achiduHex`, `padiVari`, `Koappu` |
| [`std/sorgal.iyal`](../std/sorgal.iyal) | `seku sorgal { ... }` | `sorgalTrim`, `sorgalSplit`, `sorgalMaattru`, `sorgalToEn`, `SorgalValar` |
| [`std/mudivu.iyal`](../std/mudivu.iyal) | `seku mudivu { ... }` | `Thervu<T>` (`Ulladhu`, `Illai`), `Mudivu<T, E>` (`Ok`, `Err`) |
| [`std/cli.iyal`](../std/cli.iyal) | `seku cli { CliArgs }` | `CliArgs` (`hasFlag`, `getOpt`, `posCount`, `posAt`) |
| [`std/ninaivu.iyal`](../std/ninaivu.iyal) | `seku ninaivu { ... }` | `BytesView`, `NinaivuOthukki`, `AdukkuNinaivu`, `KuttaiNinaivu` |
| [`std/pattiyal.iyal`](../std/pattiyal.iyal) | `seku pattiyal { ... }` | `Pattiyal<T>`, `EnPattiyal`, `thiraippu<T>`, `enNerpaduthu`, `enBsearch` |
| [`std/adukku.iyal`](../std/adukku.iyal) | `seku adukku { Adukku }` | `Adukku<T>` LIFO stack |
| [`std/attavanai.iyal`](../std/attavanai.iyal) | `seku attavanai { ... }` | `Attavanai<K, V>` auto-rehashing hash map, `hashEn`, `eqEn`, `hashSorgal` |
| [`std/ringbuf.iyal`](../std/ringbuf.iyal) | `seku ringbuf { RingBuf }` | `RingBuf<T>` fixed-capacity FIFO ring buffer |
| [`std/kanitham.iyal`](../std/kanitham.iyal) | `seku kanitham { ... }` | Math, trig, RNG (`Xorshift64`), bit wrappers, `Vec2`/`Vec3`/`Vec4`/`Mat4` |
| [`std/atomics.iyal`](../std/atomics.iyal) | `seku atomics { AtomicEn }` | `AtomicEn` (`load`, `store`, `fetchAdd`, `fetchSub`, `cas`) |
| [`std/neram.iyal`](../std/neram.iyal) | `seku neram { ... }` | `neramNs`, `neramMs`, `neramUnixMs`, `neramThookamMs`, `NeramAlavai` |
| [`std/path.iyal`](../std/path.iyal) | `seku path { ... }` | `pathJoin`, `pathFilename`, `pathParent`, `pathExt`, `pathIsAbs` |
| [`std/fs.iyal`](../std/fs.iyal) | `seku fs { ... }` | `fsUlladha`, `fsPadiSorgal`, `fsPadiVarigal`, `fsEzhuthuSorgal`, `fsListDir` |
| [`std/os.iyal`](../std/os.iyal) | `seku os { ... }` | `soozhalMadhippu`, `kattalaiIyakku`, `kattalaiVeliyidu`, `nadappuIdam` |
| [`std/syscalls.iyal`](../std/syscalls.iyal) | `seku syscalls { ... }` | POSIX/Win32 fd wrappers + `ninaivuMap`, `ninaivuUnmap` |
| [`std/net.iyal`](../std/net.iyal) | `seku net { ... }` | `ValaiThodarbu` (TCP), `UdpThodarbu` (UDP), DNS, timeouts, non-blocking |
| [`std/reactor.iyal`](../std/reactor.iyal) | `seku reactor { ... }` | `Reactor` (`addFd`, `modFd`, `wait`, `isReady`, `firstReadyFd`) |
| [`std/packet.iyal`](../std/packet.iyal) | `seku packet { PacketBuf }` | `PacketBuf` binary big/little-endian serializer |
| [`std/http.iyal`](../std/http.iyal) | `seku http { ... }` | `httpParseRequest`, `httpParseResponse`, `httpGetHeader`, `httpGetIpv4` |
| [`std/json.iyal`](../std/json.iyal) | `seku json { ... }` | `jsonPadi`, `JsonMadhippu`, `jsonAzhikkavum` |
| [`std/nool.iyal`](../std/nool.iyal) | `seku nool { ... }` | `Nool`, `Thadai` mutex, `Vaaykal<T>` channel, `EnThadai` semaphore |
| [`std/kuriyeedu.iyal`](../std/kuriyeedu.iyal) | `seku kuriyeedu { ... }` | `hexEncode`/`hexDecode`, `base64Encode`/`base64Decode`, `crc32Sorgal`, `sha256Hex` |
| [`std/log.iyal`](../std/log.iyal) | `seku log { ... }` | `LogConfig`, `LOG_DEBUG`..`LOG_ERROR`, `logDebug`/`logInfo`/`logWarn`/`logError` |
| [`std/effi.iyaleffi`](../std/effi.iyaleffi) | `seku effi { ... }` | Raw libc, POSIX/Win32, pthread, time, and socket externs |

---

## 1. Console, File Streams, Error Types & CLI

### `std/io.iyal`
- **Printing helpers:** `achidu(msg)`, `achiduVari(msg)`, `achiduInline(msg)`, `achiduEzhuthu(c)`, `achiduEn(val)`, `achiduEnInline(val)`, `achiduUen(val)`, `achiduUenInline(val)`, `achiduHex(val)`, `achiduBool(b)`, `achiduThasam(val)` (handles `NaN`, rounding/carry, large exponents).
- **Stdin reader:** `padiVari() : sorgal` — dynamically reads a full line of arbitrary length from stdin (strips `\r` and `\n`, returns heap-allocated `sorgal`).
- **RAII File handle (`Koappu`):**
  - `Koappu(path : sorgal, mode : sorgal)`
  - `thiranthadhaa() : boolium`
  - `ezhuthuSorgal(data : sorgal) : u_alavu`
  - `padiBytes(buf : *ezhuthu, max_len : u_alavu) : u_alavu`
  - `moodu() : inmai` (also invoked automatically via `azhi()`).

### `std/mudivu.iyal`
- `vagai Thervu<T> pattiyal { Ulladhu(T), Illai }`
- `vagai Mudivu<T, E> pattiyal { Ok(T), Err(E) }`

Both integrate directly with `?` early-return propagation and `??` fallback coalescing.

### `std/cli.iyal`
- `CliArgs(args : [sorgal])` — parses `thodakkam(args : [sorgal])`:
  - `hasFlag(flag : sorgal) : boolium`
  - `getOpt(key : sorgal, fallback : sorgal = "") : sorgal` / `getOptInt(key : sorgal, fallback : en = 0) : en`
  - `posCount() : en` / `posAt(idx : en) : sorgal` / `subcommand() : sorgal`

---

## 2. Strings (`std/sorgal.iyal`)

### Slice & Allocation-Free Operations
- `sorgalAlavu(s : sorgal) : u_alavu`
- `sorgalSamam(a : sorgal, b : sorgal) : boolium`
- `sorgalSamamIgnoreCase(a : sorgal, b : sorgal) : boolium`
- `sorgalKandu(s : sorgal, ch : ezhuthu) : en` — first index of char or `-1`
- `sorgalLastIndexOf(s : sorgal, ch : ezhuthu) : en` — last index of char or `-1`
- `sorgalKanduSub(haystack : sorgal, needle : sorgal, start : u_alavu = 0) : en` — substring search from offset or `-1`
- `sorgalSubstr(s : sorgal, start : u_alavu, count : u_alavu) : sorgal` — clamped substring slice
- `sorgalUlladha(haystack : sorgal, needle : sorgal) : boolium`
- `sorgalThodakkamUlladha(s : sorgal, prefix : sorgal) : boolium`
- `sorgalEndsWith(s : sorgal, suffix : sorgal) : boolium`
- `sorgalTrim(s : sorgal) : sorgal` — zero-copy slice trimming `' '`, `'\t'`, `'\r'`, `'\n'`
- `sorgalToEn(raw : sorgal) : Mudivu<en, en>` — trimmed signed integer parser

### Transforming & Building Strings
- `sorgalSer(a : sorgal, b : sorgal) : sorgal` — concatenate
- `sorgalLower(s : sorgal) : sorgal` / `sorgalUpper(s : sorgal) : sorgal` — ASCII case conversion
- `sorgalSplit(s : sorgal, delim : ezhuthu) : Pattiyal<sorgal>` — split into `Pattiyal` of zero-copy slices
- `sorgalLines(s : sorgal) : Pattiyal<sorgal>` — split on `\n` and strip trailing `\r`
- `sorgalJoin(parts : *Pattiyal<sorgal>, sep : sorgal) : sorgal` — join slices with delimiter
- `sorgalRepeat(s : sorgal, count : en) : sorgal` — repeat string `count` times
- `sorgalMaattru(s : sorgal, oldSub : sorgal, newSub : sorgal) : sorgal` — replace all occurrences
- `sorgalPadLeft(s : sorgal, width : en, padCh : ezhuthu = ' ') : sorgal` / `sorgalPadRight(...)` — fixed-width padding
- `sorgalIsDigit(c : ezhuthu) : boolium` / `sorgalIsAlpha(c : ezhuthu) : boolium` — ASCII char predicates
- **RAII String Builder (`SorgalValar`):**
  - `SorgalValar()`
  - `serkkavum(s)`, `serkkavumEzhuthu(c)`, `serkkavumEn(val)`, `serkkavumBool(b)`
  - `alavuKandu() : u_alavu`, `azhikkavum()`, `sorgalAakku() : sorgal`, `azhi()`

---

## 3. Memory, Buffers & Collections

### `std/ninaivu.iyal`
- **Byte utilities:** `ninaivuNagarthu`, `ninaivuAmaippu`, `ninaivuPoojyam`, `ninaivuOppeedu`.
- **`BytesView` (`kattamaippu` + `virivu`):** `{ ptr : *ezhuthu, alavu_len : u_alavu }` with `isEmpty()`, `byteAt(idx)`, `slice(start, end)`, `equals(other)`, `startsWith(prefix)`, plus `sorgalToBytes(s)` and `bytesViewToSorgal(bv)`.
- **`NinaivuOthukki` (`oppu`):** Allocator interface `seyal othukku(bytes : u_alavu) : *ezhuthu`.
- **`AdukkuNinaivu`:** Linear bump/arena allocator implementing `NinaivuOthukki`: `othukku(bytes)`, `othukkuAligned(bytes, align)`, `meettamai()` (reset), `payanAlavu()`, `meedham()`, `azhikkavum()`, `azhi()`.
- **`KuttaiNinaivu`:** `O(1)` free-list fixed-block pool allocator: `KuttaiNinaivu(blk_sz, count)`, `othukku()`, `viduvikkavum(idx)`, `viduvikkavumPtr(ptr) : boolium`, `freeCount() : u_alavu`, `azhi()`.

### `std/pattiyal.iyal`
- **`Pattiyal<T>`:** Generic auto-resizing vector (`azhi()` RAII cleanup):
  - `Pattiyal<T>(initial_cap : en)`
  - `reserve(minCap : en)`
  - `serkkavum(val : T)`, `edukkavum(idx : en) : T` (bounds-guarded), `maattru(idx : en, val : T)` (bounds-guarded)
  - `neekkuKadaisi() : T`, `tryPop(outVal : *T) : boolium`, `neekkuKadaisiOpt() : Thervu<T>`, `firstOpt() : Thervu<T>`, `lastOpt() : Thervu<T>`
  - `clear()`, `alavuKandu() : en`, `ulloorPtr() : *T`, `azhikkavum()`
- **`EnPattiyal`:** Non-generic `en` dynamic vector with identical API.
- **Algorithms:**
  - `thiraippu<T>(arr : *T, len : en)` — generic in-place reverse
  - `enNerpaduthu(arr : *en, len : en)` — hybrid `O(n log n)` quicksort + insertion sort (`enQsortRange`)
  - `enBsearch(arr : *en, len : en, target : en) : en` — binary search (`-1` if absent)
  - `enContains(arr, len, target) : boolium`, `enKandu(arr, len, target)`, `enThiraippu(arr, len)`, `enKoottu(arr, len)`

### `std/adukku.iyal` & `std/ringbuf.iyal`
- **`Adukku<T>(initial_cap)`:** Generic RAII LIFO stack (`thallu`, `eduMel`, `paar`, `kaaliya`, `alavuKandu`, `azhikkavum`, `azhi`).
- **`RingBuf<T>(capacity = 16)`:** Generic RAII circular buffer (`push`, `pop`, `neelam`, `kalii`, `muzhudhu`, `azhikkavum`, `azhi`).

### `std/attavanai.iyal`
- **`Attavanai<K, V>(capacity, hfn, efn)`:** Open-addressing linear-probe hash map with tombstones, **automatic 2x rehash at >= 70% load**, RAII `azhi()`:
  - Built-in key helpers: `hashEn(en)`, `eqEn(en, en)`, `hashSorgal(sorgal)`, `eqSorgal(sorgal, sorgal)`
  - Methods: `podu(key, val)`, `edukkavum(key, fallback) : V`, `getOrPut(key, defaultVal) : V`, `ulladha(key) : boolium`, `neekku(key) : boolium`, `rehash(newCap)`, `clear()`, `alavuKandu() : en`, `azhikkavum()`.

---

## 4. Math, Atomics & Time

### `std/kanitham.iyal`
- **Constants:** `KANITHAM_PI`, `KANITHAM_E`.
- **Scalar & trig:** `absEn`, `absThasam`, `minEn`, `maxEn`, `clampEn`, `minThasam`, `maxThasam`, `clampThasam`, `powEn`, `sqrtThasam`, `floorThasam`, `ceilThasam`, `degToRad`, `radToDeg`, `sinThasam`, `cosThasam`, `tanThasam`, `atanThasam`, `atan2Thasam`, `asinThasam`, `acosThasam`, `lerpThasam`, `smoothstepThasam`.
- **Bits & RNG:** `bitCount`, `bitClz`, `bitCtz`, `bswap32`, `bswap64`, `Xorshift64` (`adutha`, `varambu`, `nextRange`).
- **Game Linear Algebra:** `Vec2`, `Vec3`, `Vec4`, `Mat4` structs with `vec2*` (`vec2Norm`, `vec2Dist`), `vec3*` (`vec3Norm`, `vec3Dist`, `vec3Lerp`), `mat4Identity`, `mat4Translate`, `mat4Scale`, `mat4MulVec4`, `mat4Mul`.

### `std/atomics.iyal` & `std/neram.iyal`
- **`AtomicEn(initial = 0)`:** RAII atomic `en` counter (`load`, `rawPtr`, `store`, `fetchAdd`, `fetchSub`, `cas`).
- **`neram`:** `neramNs()`, `neramMs()`, `neramUnixMs()`, `neramThookamMs(ms)`, and RAII/stopwatch `NeramAlavai` (`meettamai()`, `kadandhaNs()`, `kadandhaMs()`, `td()` delta seconds).

---

## 5. Paths, Filesystem, OS & Syscalls

- **`std/path.iyal`:** `pathIsSep`, `pathJoin`, `pathFilename`, `pathParent`, `pathExt`, `pathStem`, `pathHasExt`, `pathIsAbs`, `pathNormalize`.
- **`std/fs.iyal`:** `fsUlladha`, `fsAdaippuUlladha`, `fsAdaippuUruvaakku`, `fsAzhi`, `fsPadiSorgal(path) : Mudivu<sorgal, en>`, `fsPadiVarigal(path) : Mudivu<Pattiyal<sorgal>, en>`, `fsEzhuthuSorgal`, `fsSerSorgal`, `fsCopyFile(src, dst)`, `fsFileSize(path)`, `fsListDir`, `fsAzhikkavumSorgal`.
- **`std/os.iyal`:** `soozhalMadhippu`, `soozhalUlladha`, `soozhalAmaippu`, `nadappuIdam`, `kattalaiIyakku`, `kattalaiVeliyidu` (`KattalaiResult { output, exit_code }`), `neramSec`, `iyakkuClock`, `veliyeru`.
- **`std/syscalls.iyal`:** `FD_STDIN`/`FD_STDOUT`/`FD_STDERR`, `O_*_IYAL`, `amaippuThira`, `amaippuPadi`, `amaippuEzhuthu`, `amaippuEzhuthuSorgal`, `stdoutEzhuthu`, `stderrEzhuthu`, `amaippuMoodu`, `amaippuNagar`, `seyalId`, `ninaivuMap`, `ninaivuUnmap`.

---

## 6. Networking, Event Reactor, Packets, HTTP & JSON

### `std/net.iyal`
- **IPv4/DNS helpers:** `htonsIyal`, `ntohsIyal`, `ipv4Pack`, `ipv4Parse`, `netResolveIpv4`, `sockBindIpv4`, `sockSetNonblocking`, `sockSetTimeoutMs`, `sockPort`, `sockPollRead`, `sockClose`.
- **TCP (`ValaiThodarbu`):** RAII TCP socket (`ValaiThodarbu(existing_fd = -1)`):
  - `seriyadhaa()`, `rawFd()`, `adoptFd(new_fd)`
  - Client: `inai(ip, port)`, `inaiHost(host, port)`
  - Server: `kattupaduthu(ip, port)`, `kel(backlog)`, `etru() : en`, `etruClient() : ValaiThodarbu`
  - I/O & options: `anuppu(data)`, `sendAll(data) : boolium`, `peru(buf, max_len)`, `recvExact(buf, exact_len) : boolium`, `pollRead(timeout_ms)`, `setNonblocking`, `setNodelay`, `setReuseaddr`, `setTimeoutMs`, `port()`, `moodu()`, `azhi()`.
- **UDP (`UdpThodarbu`):** RAII datagram socket (`kattupaduthu`, `port`, `setNonblocking`, `setTimeoutMs`, `pollRead`, `anuppuTo`, `anuppuSorgalTo`, `peruFrom`, `moodu`, `azhi`).

### `std/reactor.iyal`
- Constants: `REACTOR_READ`, `REACTOR_WRITE`, `REACTOR_ERR`.
- **`Reactor(initial_cap = 16)`:** Cross-platform `poll`/`WSAPoll` event loop (`addFd`, `removeFd`, `modFd`, `wait(timeout_ms)`, `count()`, `fdAt(idx)`, `eventsAt(idx)`, `isReady(idx, mask)`, `firstReadyFd(mask)`, `azhikkavum()`, `azhi()`).

### `std/packet.iyal`, `std/http.iyal` & `std/json.iyal`
- **`PacketBuf(initial_cap = 128)`:** Wire-order encoder/decoder (`writeU8`/`U16Be`/`U32Be`/`U32Le`/`U64Be`/`writeSorgal`, `readU8`..`readSorgal`, `fromBytes`, `rewind`, `meettamai`, `azhi()`).
- **`http`:** `HttpKori`, `HttpBathil`, `httpParseRequest`, `httpParseResponse`, `httpGetHeader(raw, key)` (case-insensitive), `httpGetQueryParam(path, key)`, `httpStatusText(status)`, `httpFormatResponse`, `httpFormatGet`, `httpGetIpv4` (`Content-Length`-bounded reader).
- **`json`:** `JsonVagai` (`J_VERUMAI`, `J_BOOL`, `J_EN`, `J_SORGAL`, `J_PATTIYAL`, `J_PORUL`), `jsonPadi(src) : *JsonMadhippu`, DOM builders (`jsonVerumai`, `jsonBool`, `jsonEn`, `jsonSorgal`, `jsonPattiyal`, `jsonPorul`), `jsonEzhuthu(node) : sorgal` serializer, accessors (`vagaiKandu`, `boolPeru`, `intPeru`, `enPeru`, `sorgalPeru`, `alavuKandu`, `uruPeru`, `ulladha`, `saaviPeru`), `pushItem`, `putEntry`, and `jsonAzhikkavum`.

---

## 7. Concurrency (`std/nool.iyal`)

- `noolThoongu(ms : en)` — sleep thread.
- **`Nool(task : seyal() : inmai)`:** OS thread handle with `inai()` and RAII `azhi()`.
- **`Thadai()`:** RAII mutex (`poottu()`, `thira()`).
- **`Vaaykal<T>(capacity = 16)`:** Thread-safe bounded channel:
  - Blocking: `anuppu(val)`, `peru() : T`, `peruInto(outVal : *T) : boolium` (returns `illai` only when closed & drained)
  - Non-blocking: `tryAnuppu(val) : boolium`, `tryPeru(outVal : *T) : boolium`
  - Management: `alavuKandu()`, `moodu()`, `azhi()`.
- **`EnThadai(initial = 0)`:** Counting semaphore (`pudi()`, `tryPudi() : boolium`, `vidu(permits = 1)`, RAII `azhi()`).

---

## 8. Encoding, Hashing & Logging

### `std/kuriyeedu.iyal`
- **Hexadecimal:** `hexEncode(data : sorgal) : sorgal`, `hexEncodeBytes(ptr : *u_en8, len : u_alavu) : sorgal`, `hexDecode(hex : sorgal) : Mudivu<sorgal, en>`.
- **Base64 (RFC 4648):** `base64Encode(data : sorgal) : sorgal`, `base64Decode(b64 : sorgal) : Mudivu<sorgal, en>`.
- **Checksums & Cryptographic Hash:** `crc32Bytes(ptr, len) : u_en32`, `crc32Sorgal(s) : u_en32`, `sha256Bytes(ptr : *u_en8, len : u_alavu, outDigest : *u_en8)`, `sha256Hex(s : sorgal) : sorgal` (FIPS 180-4 SHA-256).

### `std/log.iyal`
- **Level constants:** `LOG_DEBUG`, `LOG_INFO`, `LOG_WARN`, `LOG_ERROR`.
- **`LogConfig(level = 1)`:** `setLevel(level)`, `debug(msg)`, `info(msg)`, `warn(msg)`, `error(msg)`.
- **Free helpers:** `logDebug(msg)`, `logInfo(msg)`, `logWarn(msg)`, `logError(msg)`.
