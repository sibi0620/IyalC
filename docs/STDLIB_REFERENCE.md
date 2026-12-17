# Iyal Standard Library Reference (`std/`)

The Iyal standard library provides 26 `.iyal` modules including [`std/ffi.iyal`](../std/ffi.iyal), covering console & file I/O, UTF-8 string utilities, arenas/pools, generic containers (`Pattiyal`, `Adukku`, `Attavanai`, `Kootam`, `RingBuf`), sorting/searching, encoding/hashing (Hex, Base64, CRC32, SHA-256), logging, math/SIMD helpers, atomics, high-resolution timers, paths, OS/syscalls, non-blocking sockets, an epoll/poll `Reactor`, HTTP/JSON, and threads/channels.

All public functions and methods follow **camelCase** naming.

---

## Quick Module Index

| Module | Import (`serku ...;`) | Core Exports |
|---|---|---|
| [`std/io.iyal`](../std/io.iyal) | `serku io { ... };` | `achiduHex`, `achiduInline`, `achiduEzhuthu`, `padiVari`, `Koappu` (use built-in `achidu`/`achiduVari` for formatted output) |
| [`std/sorgal.iyal`](../std/sorgal.iyal) | `serku sorgal { ... };` | `sorgalTrim`, `sorgalSplit`, `sorgalMaattru`, `sorgalToEn`, `SorgalValar` |
| [`std/mudivu.iyal`](../std/mudivu.iyal) | `serku mudivu { ... };` | `Thervu<T>` (`Ulladhu`, `Illai`), `Mudivu<T, E>` (`Ok`, `Err`) |
| [`std/cli.iyal`](../std/cli.iyal) | `serku cli { CliArgs };` | `CliArgs` (`hasFlag`, `getOpt`, `posCount`, `posAt`) |
| [`std/ninaivu.iyal`](../std/ninaivu.iyal) | `serku ninaivu { ... };` | `ninaivuPudhu`/`ninaivuMeelOthukku`/`ninaivuVidu`, `BytesView`, `NinaivuOthukki`, `AdukkuNinaivu`, `KuttaiNinaivu` |
| [`std/pattiyal.iyal`](../std/pattiyal.iyal) | `serku pattiyal { ... };` | `Pattiyal<T>`, `thiraippu<T>`, `enNerpaduthu`, `enBsearch` |
| [`std/adukku.iyal`](../std/adukku.iyal) | `serku adukku { Adukku };` | `Adukku<T>` LIFO stack |
| [`std/attavanai.iyal`](../std/attavanai.iyal) | `serku attavanai { ... };` | `Attavanai<K, V>` auto-rehashing hash map, `hashEn`, `eqEn`, `hashSorgal`, `eqSorgal` |
| [`std/kootam.iyal`](../std/kootam.iyal) | `serku kootam { Kootam };` | `Kootam<T>` generic open-addressing hash set (`union`, `intersect`, `uruppugal`) |
| [`std/ringbuf.iyal`](../std/ringbuf.iyal) | `serku ringbuf { RingBuf };` | `RingBuf<T>` fixed-capacity FIFO ring buffer |
| [`std/kanitham.iyal`](../std/kanitham.iyal) | `serku kanitham { ... };` | Math, trig, RNG (`Xorshift64`), bit wrappers, `Vec2`/`Vec3`/`Vec4`/`Mat4` |
| [`std/atomics.iyal`](../std/atomics.iyal) | `serku atomics { AtomicEn };` | `AtomicEn` (`load`, `store`, `fetchAdd`, `fetchSub`, `cas`) |
| [`std/neram.iyal`](../std/neram.iyal) | `serku neram { ... };` | `neramNs`, `neramMs`, `neramUnixMs`, `neramThookamMs`, `NeramAlavai` |
| [`std/path.iyal`](../std/path.iyal) | `serku path { ... };` | `pathJoin`, `pathFilename`, `pathParent`, `pathExt`, `pathIsAbs` |
| [`std/fs.iyal`](../std/fs.iyal) | `serku fs { ... };` | `fsUlladha`, `fsPadiSorgal`, `fsPadiVarigal`, `fsEzhuthuSorgal`, `fsListDir` |
| [`std/os.iyal`](../std/os.iyal) | `serku os { ... };` | `soozhalMadhippu`, `kattalaiIyakku`, `kattalaiVeliyidu`, `nadappuIdam` |
| [`std/syscalls.iyal`](../std/syscalls.iyal) | `serku syscalls { ... };` | Kernel `syscall!` on Linux (`x86_64`/`aarch64`) + Win/macOS FFI wrappers, `ninaivuMap`, `ninaivuUnmap` |
| [`std/net.iyal`](../std/net.iyal) | `serku net { ... };` | `ValaiThodarbu` (TCP), `UdpThodarbu` (UDP), DNS, timeouts, non-blocking |
| [`std/reactor.iyal`](../std/reactor.iyal) | `serku reactor { ... };` | `Reactor` (`addFd`, `modFd`, `wait`, `isReady`, `firstReadyFd`) |
| [`std/packet.iyal`](../std/packet.iyal) | `serku packet { PacketBuf };` | `PacketBuf` binary big/little-endian serializer |
| [`std/http.iyal`](../std/http.iyal) | `serku http { ... };` | `httpParseRequest`, `httpParseResponse`, `httpGetHeader`, `httpGetIpv4` |
| [`std/json.iyal`](../std/json.iyal) | `serku json { ... };` | `jsonPadi`, `JsonMadhippu`, `jsonAzhikkavum` |
| [`std/nool.iyal`](../std/nool.iyal) | `serku nool { ... };` | `Nool`, `Thadai` mutex, `Vaaykal<T>` channel, `EnThadai` semaphore |
| [`std/kuriyeedu.iyal`](../std/kuriyeedu.iyal) | `serku kuriyeedu { ... };` | `hexEncode`/`hexDecode`, `base64Encode`/`base64Decode`, `crc32Sorgal`, `sha256Hex` |
| [`std/log.iyal`](../std/log.iyal) | `serku log { ... };` | `LogConfig`, `LOG_DEBUG`..`LOG_ERROR`, `logDebug`/`logInfo`/`logWarn`/`logError` |
| [`std/ffi.iyal`](../std/ffi.iyal) | `serku ffi { ... };` | Raw libc, POSIX/Win32, pthread, time, and socket externs (`veliyil thoguppu ffi;`) |

---

## 1. Console, File Streams, Error Types & CLI

### `std/io.iyal`
- **Printing helpers:** `achiduInline(msg)`, `achiduEzhuthu(c)`, `achiduHex(val)` (use built-in `achidu` and `achiduVari` for general/formatted console output).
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
  - `getOpt(key : sorgal, fallback : sorgal = "") : sorgal` / `getOptInt(key : sorgal, fallback : en64 = 0) : en64`
  - `posCount() : en64` / `posAt(idx : en64) : sorgal` / `subcommand() : sorgal`

---

## 2. Strings (`std/sorgal.iyal`)

### Slice & Allocation-Free Operations
- `s.alavu` (`u_alavu`), `a + b` (concatenation), `a == b` (equality) — built into `sorgal` directly.
- `sorgalSamamIgnoreCase(a : sorgal, b : sorgal) : boolium`
- `sorgalKandu(s : sorgal, ch : ezhuthu) : en64` — first index of char or `-1`
- `sorgalLastIndexOf(s : sorgal, ch : ezhuthu) : en64` — last index of char or `-1`
- `sorgalKanduSub(haystack : sorgal, needle : sorgal, start : u_alavu = 0) : en64` — substring search from offset or `-1`
- `sorgalSubstr(s : sorgal, start : u_alavu, count : u_alavu) : sorgal` — clamped substring slice
- `sorgalUlladha(haystack : sorgal, needle : sorgal) : boolium`
- `sorgalThodakkamUlladha(s : sorgal, prefix : sorgal) : boolium`
- `sorgalEndsWith(s : sorgal, suffix : sorgal) : boolium`
- `sorgalTrim(s : sorgal) : sorgal` — zero-copy slice trimming `' '`, `'\t'`, `'\r'`, `'\n'`
- `sorgalToEn(raw : sorgal) : Mudivu<en64, en64>` — trimmed signed integer parser

### Transforming & Building Strings
- `sorgalLower(s : sorgal) : sorgal` / `sorgalUpper(s : sorgal) : sorgal` — ASCII case conversion
- `sorgalSplit(s : sorgal, delim : ezhuthu) : Pattiyal<sorgal>` — split into `Pattiyal` of zero-copy slices
- `sorgalLines(s : sorgal) : Pattiyal<sorgal>` — split on `\n` and strip trailing `\r`
- `sorgalJoin(parts : *Pattiyal<sorgal>, sep : sorgal) : sorgal` — join slices with delimiter
- `sorgalRepeat(s : sorgal, count : en64) : sorgal` — repeat string `count` times
- `sorgalMaattru(s : sorgal, oldSub : sorgal, newSub : sorgal) : sorgal` — replace all occurrences
- `sorgalPadLeft(s : sorgal, width : en64, padCh : ezhuthu = ' ') : sorgal` / `sorgalPadRight(...)` — fixed-width padding
- `sorgalIsDigit(c : ezhuthu) : boolium` / `sorgalIsAlpha(c : ezhuthu) : boolium` — ASCII char predicates
- `sorgalUtf8Len(s : sorgal) : u_alavu` / `sorgalCount(s : sorgal, ch : ezhuthu) : en64` — UTF-8 codepoint length & character frequency count
- **RAII String Builder (`SorgalValar`):**
  - `SorgalValar()`
  - `serkkavum(s)`, `serkkavumEzhuthu(c)`, `serkkavumEn(val)`, `serkkavumBool(b)`
  - `alavuKandu() : u_alavu`, `azhikkavum()` / `clear()`, `sorgalAakku() : sorgal`, `azhi()`

---

## 3. Memory, Buffers & Collections

### `std/ninaivu.iyal`
- **Heap allocator facade:** `ninaivuPudhu(bytes)`, `ninaivuMeelOthukku(ptr, bytes)`, `ninaivuVidu(ptr)` (isolates stdlib heap FFI behind pure-Iyal entrypoints).
- **Byte utilities:** `ninaivuNagarthu`, `ninaivuAmaippu`, `ninaivuPoojyam`, `ninaivuOppeedu`.
- **`BytesView` (`kattamaippu` + `virivu`):** `{ ptr : *ezhuthu, alavu_len : u_alavu }` with `isEmpty()`, `byteAt(idx)`, `alavuKandu()`, `edukkavum(idx)`, `slice(start, end)`, `equals(other)`, `startsWith(prefix)`, `ovvondraga` iteration, plus `sorgalToBytes(s)` and `bytesViewToSorgal(bv)`.
- **`NinaivuOthukki` (`oppu`):** Allocator interface `seyal othukku(bytes : u_alavu) : *ezhuthu`.
- **`AdukkuNinaivu`:** Linear bump/arena allocator implementing `NinaivuOthukki`: `othukku(bytes)`, `othukkuAligned(bytes, align)`, `meettamai()` (reset), `payanAlavu()`, `meedham()`, `azhikkavum()`, `azhi()`.
- **`KuttaiNinaivu`:** `O(1)` free-list fixed-block pool allocator: `KuttaiNinaivu(blk_sz, count)`, `othukku()`, `viduvikkavum(idx)`, `viduvikkavumPtr(ptr) : boolium`, `freeCount() : u_alavu`, `azhi()`.

### `std/pattiyal.iyal`
- **`Pattiyal<T>`:** Generic auto-resizing vector (`azhi()` RAII cleanup):
  - `Pattiyal<T>(initial_cap : en64)`
  - `reserve(minCap : en64)`
  - `serkkavum(val : T)`, `edukkavum(idx : en64) : T` (bounds-guarded), `maattru(idx : en64, val : T)` (bounds-guarded)
  - `neekkuKadaisi() : T`, `tryPop(outVal : *T) : boolium`, `neekkuKadaisiOpt() : Thervu<T>`, `firstOpt() : Thervu<T>`, `lastOpt() : Thervu<T>`
  - `map(fn : seyal(T) : T) : Pattiyal<T>`, `filter(pred : seyal(T) : boolium) : Pattiyal<T>`, `any(pred : seyal(T) : boolium) : boolium`, `all(pred : seyal(T) : boolium) : boolium`, `forEach(fn : seyal(T) : inmai)`
  - `clear()`, `isEmpty() : boolium`, `alavuKandu() : en64`, `ulloorPtr() : *T`, `azhikkavum()`
- **Algorithms:**
  - `pattiyalMap<T, U>(p : *Pattiyal<T>, fn : seyal(T) : U) : Pattiyal<U>` — generic cross-type transform
  - `thiraippu<T>(arr : *T, len : en64)` — generic in-place reverse
  - `enNerpaduthu(arr : *en64, len : en64)` — hybrid `O(n log n)` quicksort + insertion sort (`enQsortRange`)
  - `enBsearch(arr : *en64, len : en64, target : en64) : en64` — binary search (`-1` if absent)
  - `enContains(arr, len, target) : boolium`, `enKandu(arr, len, target)`, `enThiraippu(arr, len)`, `enKoottu(arr, len)`

### `std/adukku.iyal` & `std/ringbuf.iyal`
- **`Adukku<T>(initial_cap = 8)`:** Auto-resizing generic RAII LIFO stack (`reserve`, `thallu`, `eduMel`, `tryPop`, `eduMelOpt`, `paar`, `paarOpt`, `edukkavum`, `clear`, `kaaliya`, `alavuKandu`, `capacity`, `azhikkavum`, `azhi`), iterable via `ovvondraga`.
- **`RingBuf<T>(capacity = 16)`:** Generic RAII circular buffer (`push` bounded, `pushGrow`/`reserve` resizable, `pop`, `peek`, `popOpt`, `peekOpt`, `edukkavum`, `clear`, `alavuKandu`, `capacity`, `neelam`, `kalii`, `muzhudhu`, `azhikkavum`, `azhi`), iterable in FIFO order via `ovvondraga`.

### `std/attavanai.iyal`
- **`Attavanai<K, V>(capacity, hfn, efn)`:** Open-addressing linear-probe hash map with tombstones, **automatic 2x rehash at >= 70% load**, RAII `azhi()`:
  - Built-in key helpers: `hashEn(en64)`, `eqEn(en64, en64)`, `hashSorgal(sorgal)`, `eqSorgal(sorgal, sorgal)`
  - Methods: `podu(key, val)`, `edukkavum(key, fallback) : V`, `kanduOpt(key) : Thervu<V>`, `getOrPut(key, defaultVal) : V`, `ulladha(key) : boolium`, `neekku(key) : boolium`, `saavigal() : Pattiyal<K>`, `madhippugal() : Pattiyal<V>`, `entries() : Pattiyal<(K, V)>`, `rehash(newCap)`, `clear()`, `alavuKandu() : en64`, `azhikkavum()`.

### `std/kootam.iyal`
- **`Kootam<T>(capacity, hfn, efn)`:** Open-addressing linear-probe hash set with tombstones, **automatic 2x rehash at >= 70% load**, RAII `azhi()`:
  - Methods: `serkkavum(val) : boolium`, `ulladha(val) : boolium`, `neekku(val) : boolium`, `alavuKandu() : en64`, `isEmpty() : boolium`, `clear()`, `uruppugal() : Pattiyal<T>`, `union(other : *Kootam<T>) : Kootam<T>`, `intersect(other : *Kootam<T>) : Kootam<T>`, `azhikkavum()`.

---

## 4. Math, Atomics & Time

### `std/kanitham.iyal`
- **Constants:** `KANITHAM_PI`, `KANITHAM_E`.
- **Scalar & trig:** `absEn`, `absThasam`, `minEn`, `maxEn`, `clampEn`, `minThasam`, `maxThasam`, `clampThasam`, `powEn`, `sqrtThasam`, `floorThasam`, `ceilThasam`, `degToRad`, `radToDeg`, `sinThasam`, `cosThasam`, `tanThasam`, `atanThasam`, `atan2Thasam`, `asinThasam`, `acosThasam`, `lerpThasam`, `smoothstepThasam`.
- **Bits & RNG:** `bitCount`, `bitClz`, `bitCtz`, `bswap32`, `bswap64`, `Xorshift64` (`adutha`, `varambu`, `nextRange`).
- **Game Linear Algebra:** `Vec2`, `Vec3`, `Vec4`, `Mat4` structs with `virivu` operator overloads (`+`, `-`, `*` scalar, `==`, `.dot()`, `.cross()`, `.len()`, `.norm()`), `vec2*`, `vec3*`, `mat4Identity`, `mat4Translate`, `mat4Scale`, `mat4MulVec4`, `mat4Mul`.

### `std/atomics.iyal` & `std/neram.iyal`
- **`AtomicEn(initial = 0)`:** RAII atomic `en64` counter (`load`, `rawPtr`, `store`, `fetchAdd`, `fetchSub`, `cas`).
- **`neram`:** `neramNs()`, `neramMs()`, `neramUnixMs()`, `neramThookamMs(ms)`, and RAII/stopwatch `NeramAlavai` (`meettamai()`, `kadandhaNs()`, `kadandhaMs()`, `td()` delta seconds).

---

## 5. Paths, Filesystem, OS & Syscalls

- **`std/path.iyal`:** `pathIsSep`, `pathJoin`, `pathFilename`, `pathParent`, `pathExt`, `pathStem`, `pathHasExt`, `pathIsAbs`, `pathNormalize`.
- **`std/fs.iyal`:** Pure-Iyal chunked `fopen`/`fread`/`fwrite`/`fclose` file I/O (`fsPadiBytes`, `fsWriteBytes`), `fsUlladha`, `fsKooppaga`, `fsKooppaiUruvaakku`, `fsAzhi` (via `remove`), `fsPadiSorgal(path) : Mudivu<sorgal, en64>`, `fsPadiVarigal(path) : Mudivu<Pattiyal<sorgal>, en64>`, `fsEzhuthuSorgal`, `fsSerSorgal`, `fsCopyFile(src, dst)`, `fsFileSize(path)`, `fsListDir`, `fsListDirLines`, `fsAzhikkavumSorgal`.
- **`std/os.iyal`:** `soozhalMadhippu`, `soozhalUlladha`, `soozhalAmaippu`, `nadappuIdam` (Linux `syscall!` `getcwd`), `payanarId` (`getuid` on Linux), `kattalaiIyakku`, `kattalaiVeliyidu` (`KattalaiResult { exit_code, stdout }`), `neramSec` (Linux `syscall!` `clock_gettime`), `iyakkuClock`, `veliyeru`.
- **`std/syscalls.iyal`:** Uses direct Linux kernel `syscall!` on `x86_64` and `aarch64` (file, memory, process, and socket/ppoll syscalls cleanly backing `std/net.iyal` and `std/reactor.iyal` on Linux). Exports `FD_STDIN`/`FD_STDOUT`/`FD_STDERR`, `O_*_IYAL`, `amaippuThira`, `amaippuPadi`, `amaippuEzhuthu`, `amaippuEzhuthuSorgal`, `stdoutEzhuthu`, `stderrEzhuthu`, `amaippuMoodu`, `amaippuNagar`, `amaippuAzhi`, `seyalId`, `amaippuUid`, `amaippuCwd`, `amaippuClockGettimeNs`, `amaippuSleepMs`, `amaippuExit`, `amaippuMkdir`, `amaippuAccess`, `amaippuPipe`, `amaippuDup2`, `amaippuKill`, `amaippuBrk`, `amaippuSocket`, `amaippuBindIpv4`, `amaippuConnectIpv4`, `amaippuListen`, `amaippuAccept`, `amaippuSend`, `amaippuRecv`, `amaippuSendtoIpv4`, `amaippuRecvfromIpv4`, `amaippuSetSockOptInt`, `amaippuSetSockTimeoutsMs`, `amaippuSetNonblocking`, `amaippuGetsockPort`, `amaippuPollRead`, `amaippuPollMulti`, `ninaivuMap`, `ninaivuUnmap`, `ninaivuPageAlloc`, `ninaivuPageFree`.

---

## 6. Networking, Event Reactor, Packets, HTTP & JSON

### `std/net.iyal`
- **IPv4/DNS helpers:** `htonsIyal`, `ntohsIyal`, `ipv4Pack`, `ipv4Parse`, `netResolveIpv4`, `sockBindIpv4`, `sockSetNonblocking`, `sockSetTimeoutMs`, `sockPort`, `sockPollRead`, `sockClose`.
- **TCP (`ValaiThodarbu`):** RAII TCP socket (`ValaiThodarbu(existing_fd = -1)`):
  - `seriyadhaa()`, `rawFd()`, `adoptFd(new_fd)`
  - Client: `inai(ip, port)`, `inaiHost(host, port)`
  - Server: `kattupaduthu(ip, port)`, `kel(backlog)`, `etru() : en64`, `etruClient() : ValaiThodarbu`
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

- `noolThoongu(ms : en64)` — sleep thread.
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
- **Hexadecimal:** `hexEncode(data : sorgal) : sorgal`, `hexEncodeBytes(ptr : *u_en8, len : u_alavu) : sorgal`, `hexDecode(hex : sorgal) : Mudivu<sorgal, en64>`.
- **Base64 (RFC 4648):** `base64Encode(data : sorgal) : sorgal`, `base64Decode(b64 : sorgal) : Mudivu<sorgal, en64>`.
- **Checksums & Cryptographic Hash:** `crc32Bytes(ptr, len) : u_en32`, `crc32Sorgal(s) : u_en32`, `sha256Bytes(ptr : *u_en8, len : u_alavu, outDigest : *u_en8)`, `sha256Hex(s : sorgal) : sorgal` (FIPS 180-4 SHA-256).

### `std/log.iyal`
- **Level constants:** `LOG_DEBUG`, `LOG_INFO`, `LOG_WARN`, `LOG_ERROR`.
- **`LogConfig(level = 1)`:** `setLevel(level)`, `debug(msg)`, `info(msg)`, `warn(msg)`, `error(msg)`.
- **Free helpers:** `logDebug(msg)`, `logInfo(msg)`, `logWarn(msg)`, `logError(msg)`.
