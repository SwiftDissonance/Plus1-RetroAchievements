# The ∞+1 online protocol and architecture

A new design: nothing here comes from any earlier online version of this port. The version number is
`PO_VERSION` in `net/proto.h`.

Code: `net/proto.h` (constants and the codec, shared), `server/` (the server), and the game's client
layer (`port/host/online/`).

---

## 1. Architecture

```
 game (recompiled EBOOT)
   |  HLE calls: sceNet*, sceNetInet (sockets), sceHttp/sceSsl, sceNp*, sceNpMatching2,
   |             sceNetAdhoc* (zmbkilla's ad hoc layer, unchanged)
   v
 client layer (port/host/online)
   - the HTTPS stand-in: answers the game's infra commands on the PC
   - NP: sign-in, ticket, online id (from the server)
   - matching: NpMatching2 calls -> rooms on the server; events -> the game's callbacks
   - sockets: the room's UDP traffic -> relayed through the server
   - one network thread owns the connection; the game thread only queues and polls
   |
   |  ENet over UDP, default port 29001
   v
 server (server/, a library + a console program)
   - players: handshake, identity (user number, MAC, online id), capacity, timeouts
   - rooms: lobby rooms (<= 32, of 12) and party rooms (of 4), search, events
   - relay: room datagrams (scoped to the room)
   - content: the Terms and Notices texts, the lobby screens' pictures
```

**Who decides what.** The server knows rooms, members, groups and its own players. It does not
understand the game's data: room attributes, member data and messages are opaque bytes to it, with
checked lengths. The client layer translates between the game's structures (traced from the game)
and these messages.

**NAT.** Players only connect out to the server. The room owner's game "hosts" its room session,
but every datagram goes through the server, so nobody forwards ports except the server owner.

**Threads (client).** One network thread runs ENet and owns all connection state. The game thread
puts requests in a queue and takes answers and events out of another, both under a lock it only
ever tries (never waits on) in per-frame paths. HTTP requests the game makes are answered from
data the network thread already fetched (texts, pictures), under the same rule.

---

## 2. Transport

- **ENet 1.3.18** over UDP (vendored in `net/enet`, MIT). Default server port **29001**.
- **One ENet packet = one message.** The first byte is the message type.
- **Channels:**

  | Channel | Delivery | Carries |
  | --- | --- | --- |
  | 0 control | reliable, ordered | handshake, rooms, events, the directory |
  | 1 room | unreliable, unsequenced | the room's datagrams (`ROOM_DGRAM`) |
  | 2 (retired) | | was Multi Mode's relay (4.4); unused |
  | 3 bulk | reliable, ordered | content parts (`CONTENT_PART`) |
  | 4 stream | reliable, ordered | the room's streams (`ROOM_STREAM`) |

  The server sends each type on the channel above and accepts any type on any channel.
- **Timeouts:** ENet's pings. The server drops a silent connection after `timeout_ms` (default
  15 s); its rooms and groups see the player leave (cause "disconnect").

---

## 3. Encoding and limits

- Integers are **little-endian**: u8, u16, u32, u64.
- **str**: u8 length, then that many bytes of UTF-8 (no terminator, no NUL inside).
- **blob**: u16 length, then the bytes.
- A message must be **exactly** as long as its fields; anything shorter or longer is dropped
  (counted as malformed). The server never copies a field before checking its length.
- **Limits** (`net/proto.h`):

  | What | Limit |
  | --- | --- |
  | any message | 24,576 bytes (`PO_PACKET_MAX`; ENet refuses bigger at the receiver) |
  | one part of a list | about 1,200 bytes (one UDP datagram, no ENet fragments) |
  | online id | 3-16 of `A-Z a-z 0-9 - _` |
  | room: int attributes | 8 × u32 |
  | room: binary attributes | 8, of up to 256 bytes each |
  | member: binary attributes | 2, of up to 256 bytes each |
  | players | 1-4,000 (default 100), plus 1-256 spare connections (default 16); players and spare connections together at most 4,095 (ENet's peer ids) |
  | rooms | lobby rooms 0-2,000 (default 32, of 12); party rooms as many as players (default); other rooms 16 |
  | room members | 64 (lobby rooms 12, party rooms 4 by default) |
  | room message | 2,048 bytes |
  | room datagram | 4,096 bytes |
  | search | 20 rooms per request, 16 conditions, 8 attribute ids asked for |
  | fetch by id | 20 rooms |
  | text (Terms, Notices) | 16,384 bytes |

### Compound fields

**bins** (binary attributes): u8 count, then per attribute: u16 id, blob data (≤ 256). One value
per id. In a `ROOM_SET` or `MEMBER_SET`, a length of 0 removes that id.

**room**:

| Field | Type |
| --- | --- |
| id | u32 (never 0) |
| class | u8: 0 lobby, 1 party, 2 other |
| max members | u8 |
| members | u8 |
| owner | u16 member id |
| owner's user number | u32 |
| owner's online id | str |
| flags | u32: 1 password, 2 hidden, 4 closed, 8 auto-grant |
| app flags | u32, opaque (the game's own room flags) |
| ints | 8 × u32 (searchable) |
| bins | bins |

**member**:

| Field | Type |
| --- | --- |
| member id | u16, per room: the lowest free id from 16 (0x10), so 16 .. 15 + the room's size. The game needs ids of 16 to 575 (server: `P2S_FIRST_MEMBER`) |
| user number | u32 |
| session | u32 (the player's session number from WELCOME) |
| online id | str |
| flags | u8: 1 owner, 2 this is you, 4 part of a room's initial state |
| team | u8 |
| joined | u64, ms since 1970 (server clock) |
| bins | bins (≤ 2) |

---

## 4. Messages

`C->S` client to server, `S->C` server to client. Every request carries a **u32 req** chosen by the
client; the answer carries it back. `RESULT` answers requests that return nothing else (and every
request that fails).

### 4.1 Handshake

**HELLO** `0x01` C->S. The first fields (type, magic, version) keep this layout in every version.

| Field | Type |
| --- | --- |
| magic | 4 bytes `P2IO` |
| version | u16 (3) |
| install id | 16 bytes, random once per install, kept by the client |
| name | str ≤ 32 (the online id the player wants) |
| local address | 4 bytes (IPv4, as the client sees itself; for the admin's player list) |
| build | str ≤ 63 |
| capabilities | u32 (0) |
| account | str ≤ 16 (version 2): the account to log in to, "" none (Settings > NETWORK keeps one per saved server). A server with accounts off ignores it |
| plugins | u8 n (≤ 32), then n x {str ≤ 31 name, str ≤ 15 version, 32 bytes the SHA-256 of the plugin's file} (version 3): the game's loaded `.wasm` plugins. The server refuses a game whose plugins its `plugins` setting does not allow (REFUSE 34, the text names the plugin). Texture packs, models and voices are not plugins and are not reported. A modified game can lie here: this stops casual use, not a determined cheater |

**WELCOME** `0x02` S->C:

| Field | Type |
| --- | --- |
| version | u16 |
| session | u32 (this connection's number) |
| user number | u32 |
| MAC | 6 bytes |
| online id | str |
| login key | u32 (random per session) |
| server name | str ≤ 63 |
| players, max players | u16, u16 |
| lobby room size, party room size | u8, u8 |
| server time | u64, ms since 1970 |
| account | str ≤ 16 (version 2): the account logged in, as registered; "" a guest |
| role | u8 (version 2): 0 player, 1 moderator, 2 admin |

**REFUSE** `0x03` S->C: u16 code, u16 the server's version, str text (for the player). The server
then disconnects. Codes: 20 version, 21 full, 22 banned, 23 bad handshake, 27 too many connections
from the player's address, or its cool-down after a flood (`docs/server-admin.md`, "Protection";
sent as the connection opens, before any HELLO is read). 25 kicked also ends a session dropped for
flooding.

**NOTICE** `0x05` S->C: u8 kind, str text. Kinds: 22 banned (a ban made while the player is online;
the server then disconnects), 24 replaced (the same install connected again), 25 kicked, 26 server
shutting down, 28 muted (`/mute`: the player stays connected; their chat lines and Simple Mail
are dropped, `docs/server-admin.md` "Mutes"; also sent when the mute ends), 27 a limit (the chat limit dropped some of the player's lines: the player stays connected; sent to that player alone, at most once per `chat_seconds`). The client shows the
text on screen (the port's overlay), as it does a REFUSE's; a client that predates kind 28 shows it too.

**Bans** (`docs/server-admin.md`): a HELLO from a banned install id or address gets REFUSE 22, whose
text says so, with the time left and the reason ("You are banned from this server (for another
1 h 30 min). Reason: ..."). It is checked after the version, so an old client still learns to
update first.

**Accounts** (since version 2; `docs/server-admin.md` "Accounts"). With the
server's `accounts` off (the default) nothing changes: HELLO's account is ignored. With it
`optional` or `required` and HELLO naming an account, the server answers with a challenge instead
of WELCOME, and the client answers it before the handshake goes on:

**CHALLENGE** `0x06` S->C: u8 kind (1 log in: the account exists; 2 sign up: the name is free and
sign-ups are on), str the account (as registered, or as asked for a sign-up), 16 bytes salt, u32
iterations, 32 bytes server nonce (fresh random bytes for this connection).

**AUTH** `0x07` C->S: u8 kind (the challenge's), 32 bytes client nonce (random), 32 bytes value:
- log in: the **proof**; sign up: the **stored key**. Both from the password (`net/crypto.h`):
  salted = PBKDF2-HMAC-SHA-256(password, salt, iterations, 32), client key = HMAC-SHA-256(salted,
  "Client Key"), stored key = SHA-256(client key), proof = client key XOR HMAC-SHA-256(stored key,
  auth message), auth message = "P2IO login" 0, the account name in lower case, 0, server nonce,
  client nonce, salt, iterations (u32 little-endian).
- The server keeps per account only the salt, the iterations and the stored key. It checks a proof
  by taking the client key back out (proof XOR the same HMAC) and comparing its SHA-256 with the
  stored key. A sign-up's stored key becomes the account's.
- Then the rest of the handshake runs (an old session of the same account goes, the capacity, the
  identity) and WELCOME carries the account and its role. Only one AUTH per CHALLENGE; anything
  else before it is dropped; the `handshake_ms` limit covers the whole login.

**What is protected, and what is not.** The password never crosses the network, and the server
never sees or keeps it. A recorded login cannot be used again: the proof is bound to the server's
fresh nonce. A stolen accounts file cannot log anyone in (the stored key is not the client key);
it can be attacked offline, one PBKDF2 per guess (100,000 iterations by default). A recorded
**sign-up** carries the stored key, which allows the same offline guessing but not a login. The
transport is not encrypted and the server is not authenticated: someone who can change the traffic
between a player and the server (a man in the middle) can pose as the server, so sign-up and play
are only as safe as the network path. Accounts cannot stop cheating: saves stay on the player's PC.

**Refusals** (REFUSE, with a text for the player): 30 the server needs an account ("set your
account name and password for it on Settings > NETWORK"); 31 wrong name or password (the text also
says a sign-up's name is taken: a name that exists always gets a login challenge); 32 no such
account and sign-ups are closed ("ask the server's owner for an account"); 33 not a valid name (3-16
of `A-Z a-z 0-9 - _`); 22 the account is banned (time left and reason, as for any ban); 27 too many
wrong passwords from the address or for the account, or too many sign-ups from the address (the
text says how long to wait). A password the client cannot use (fewer than 6 characters) is never
sent: the client says so on screen and disconnects.

**Leaving.** The client disconnects when the game leaves Internet Multi Mode (it ends matching,
sceNpMatching2Term, only then), so each entry logs in again with the account then set; if a
connection is still open and the server, account or password changed, it logs in again too.

&
24), as a second connection from one install does: so a player whose game crashed gets straight
back in. **Identity:** with an account, the user number and MAC derive from the account's name
(the same player on any PC) and the online id is the account's name; a guest's come from the
install id, and a guest never gets a registered account's name as online id.

**INFO_GET** `0x08` C->S: req. **INFO** `0x09` S->C: req, u16 players, u16 max players, u8 lobby
rooms, u8 lobby rooms max, u8 party rooms, u8 Multi Mode parties (retired: always 0), str server name.

**RESULT** `0x10` S->C: req, u8 the request's type, u16 code. Codes: 0 ok, 1 bad request, 2 not
found, 3 room full, 4 no more rooms of that class, 5 wrong password, 6 not in that room, 7 not the
owner, 8 and 9 retired (4.4), 10 room closed, 11 too many (4.8).

**Identity rules.**
- The user number and MAC derive from the install id, so a player gets the same ones each time,
  unless they clash with someone online (then the next free value).
- MACs are locally administered (`02:...`), unique on the server.
- Online ids come from the name asked for, made valid and unique without regard to case
  (`Tester`, `Tester2`, ...).
- All of these are fixed at the handshake. A message never changes them; a packet that claims
  another player's member id or MAC is dropped.
- **Capacity.** The server accepts `max_players` (1-4,000, default 100) and keeps `spare_slots`
  (default 16) more connections, so a refusal can be sent and a reconnect gets through while the
  old connection times out. A HELLO with an install id already online replaces that session: the old one leaves
  its rooms and is disconnected (NOTICE 24), the new one starts fresh.
- Before a valid HELLO nothing else is accepted; a connection that sends none within
  `handshake_ms` (default 10 s) is dropped.

### 4.2 Rooms

A player is in **one room at a time**: creating or joining another leaves the first (cause 7).
Lobby, party and other rooms are counted apart (defaults: 32 lobby rooms of 12, enough for 384
players; party rooms as many as players; 16 other rooms).

**ROOM_CREATE** `0x20` C->S: req, u8 class, u8 max members (clamped to the class's size), u32 flags,
u32 app flags, 8 bytes password (used with flag 1), 8 × u32 ints, bins (room, ≤ 8), bins (my member
data, ≤ 2), u8 team. The creator is member 1 and owner.

**ROOM_JOIN** `0x21` C->S: req, u32 room, 8 bytes password, bins (my member data), u8 team.

Both answer, on success, with the room's **whole state**, in order on channel 0:
1. **ROOM_ENTER** `0x30`: req, room (all its bins), u16 my member id;
2. one **EV_MEMBER_IN** per member, me included, with flag 4 (initial);
3. **ROOM_READY** `0x38`: req, u32 room.

Nothing is dropped: a join into a room of 11 gets 1 + 12 + 1 messages. On failure: RESULT.

**ROOM_LEAVE** `0x22` C->S: req, u32 room, blob option (≤ 16, given to the others). RESULT.

**Events** S->C (to the room's members):

| Message | Fields |
| --- | --- |
| **EV_MEMBER_IN** `0x31` | u32 room, member |
| **EV_MEMBER_OUT** `0x32` | u32 room, u16 member, u8 cause, blob option |
| **EV_OWNER** `0x33` | u32 room, u16 new owner, u16 old owner, u8 cause |
| **EV_ROOM_GONE** `0x34` | u32 room, u8 cause: you are out (room closed, or kicked) |
| **EV_ROOM_DATA** `0x35` | u32 room, u16 who changed it, room (all bins) |
| **EV_MEMBER_DATA** `0x36` | u32 room, member |
| **EV_ROOM_MSG** `0x37` | u32 room, u16 from member, blob message |

Causes: 1 left, 2 kicked, 3 ownership given, 4 disconnected, 5 the owner left, 6 server, 7 went
into another room.

**The owner leaving.** With the auto-grant flag, ownership passes to the member who has been there
longest (`EV_MEMBER_OUT`, then `EV_OWNER` cause 5). Without it, the room closes: everyone gets
`EV_ROOM_GONE` cause 5. (Which one the game needs is traced on the game side; see STATUS.)
A room closes when its last member leaves.

**ROOM_SEARCH** `0x23` C->S: req, u8 class (255: any), u32 start index (1-based), u8 max (1-20),
u8 flags (1: only rooms with free places, not closed), u32 app flags mask, u32 app flags value (a
room matches when its app flags & mask == value & mask), u8 n conditions × {u8 attribute 0-7, u8
operator: 1 ==, 2 !=, 3 <, 4 <=, 5 >, 6 >=; u32 value}, u8 n × u16 the bin ids to return.

Hidden rooms are never found. The order: rooms with free places first, **fullest first**, then by
age; then full rooms. So lobby players fill rooms rather than scatter.

**ROOM_FETCH** `0x24` C->S: req, u8 n (≤ 20) × u32 room id, u8 n × u16 bin ids. Rooms that do not
exist are left out; hidden rooms are included.

Both answer with **SEARCH_PART** `0x39` S->C, one or more: req, u32 total (rooms matching), u32
start index, u8 part (0, 1, ...), u8 last (1 on the final part), u8 n, n × room (only the bins
asked for). Parts stay near 1,200 bytes.

**ROOM_SET** `0x25` C->S: req, u32 room, u32 flags to set, u32 flags to clear, 8 bytes password
(with flag 1 set), u32 app flags mask, u32 app flags value, u8 int mask (bit i: set ints[i]), 8 ×
u32 ints, bins (changes). RESULT, then `EV_ROOM_DATA` to every member (the sender too). More than 8
bins in all: bad request, nothing changes.

**MEMBER_SET** `0x26` C->S: req, u32 room, u8 team (255: unchanged), bins (changes). RESULT, then
`EV_MEMBER_DATA` to every member.

**ROOM_MSG** `0x27` C->S: req (0: no RESULT wanted), u32 room, u8 cast (0: all others, 1: the
listed members), u8 n × u16 member ids, blob message (≤ 2,048). Each target gets one
`EV_ROOM_MSG`; never the sender.

**ROOM_GRANT** `0x28` C->S (owner only): req, u32 room, u16 member. RESULT; `EV_OWNER` cause 3.

**ROOM_KICK** `0x29` C->S (owner only): req, u32 room, u16 member, blob option. The member gets
`EV_ROOM_GONE` cause 2; the others `EV_MEMBER_OUT` cause 2.

### 4.3 The room's datagrams

**ROOM_DGRAM** `0x40`, both ways, channel 1:

| Field | Type |
| --- | --- |
| room | u32 |
| from | u16 member id (must be the sender's own) |
| to | u16 member id (0: every other member) |
| source port | u16 (the game's socket) |
| destination port | u16 |
| datagram | the rest (≤ 4,096 bytes) |

The server forwards it **unchanged**, only to members of the sender's current room: one packet to
one member for unicast, one shared packet for "everyone". Dropped: a room that is not the
sender's, a `from` that is not the sender (spoofed), a `to` that is not in the room, the sender
itself, oversize.

**ROOM_STREAM** `0x41`, both ways, channel 4: the same fields and checks as `ROOM_DGRAM`,
forwarded reliably and in order. It carries the game's stream sockets; the client puts one byte
first: 1 connect, 2 accepted, 3 data, 4 closed, 5 refused/reset.

How the game sees it [traced]: the game's room sockets are NP P2P sockets
(`sceNetInetSocket(AF_INET, 6 datagram or 10 stream, 0)`, addresses {len, family, port at +2,
address at +4, 3658 at +8}, non-blocking, `select` with a zero timeout). The client layer gives
each member of the player's room the address 10.80.<member id high>.<member id low>; a datagram
to it becomes `ROOM_DGRAM` to that member, a stream connection to it `ROOM_STREAM` segments; what
arrives comes from that member's address and port. 0.0.0.0 and 127.x are the player.

**Chat:** the game's chat (typed text, symbol chat, short-cut words)
is a game message on these stream sockets (its stream header `03 04`, the text as UTF-16), and
between players it crosses the server as a `ROOM_MSG` to the room: the game's lobby packet
(category 4 at +0) of kind 5 at +14, in the lobby and in a party alike [a splitscreen party run,
2026-12-19: the stream frames for a line, `F0 04` from a member and `03 04` from the owner, went
only to the sender's own address]. It reaches exactly the sender's
current room, the lobby room in the lobby, the party room in a party. The game's **Simple Mail**
and partner cards in the lobby go through the server instead (4.8, 4.9).

### 4.4 Multi Mode (ad hoc): retired

Multi Mode connects the players
directly (`docs/multimode-direct.md`, `port/host/adhoc_link.c`) and never uses the server; only
Internet Multi Mode does. The server's ad hoc relay, groups and Multi Mode party directory are gone.

**Retired ids, never to be reused:** `0x50` ADHOC_JOIN, `0x51` ADHOC_LEAVE, `0x52` ADHOC_PEERS,
`0x53` EV_ADHOC_PEER, `0x54` ADHOC_MSG, `0x58` PARTY_OPEN, `0x59` PARTY_UPDATE, `0x5A`
PARTY_CLOSE, `0x5B` PARTY_LIST, `0x5C` PARTY_PART; channel 2 (it stays in the count, unused);
RESULT codes 8 (directory full) and 9 (not in an ad hoc group). The server drops these messages as
unknown (counted as malformed). INFO's "Multi Mode parties" byte stays in its place and is always 0.

### 4.5 Content

**CONTENT_GET** `0x60` C->S: req, u8 kind (1 Terms of Use, 2 Notices, 3 the lobby screens' list,
4 a picture frame), u32 id (which frame).

**CONTENT_PART** `0x61` S->C, channel 3, one or more: req, u8 kind, u32 id, u32 version, u32 total
size, u32 offset, blob data (≤ 1,024). An empty item is one part with total 0.

**CONTENT_CHANGED** `0x62` S->C: u8 kind, u32 version. Sent to everyone online when the server's
files change (checked every second), so the next login, or a lobby already showing, gets the new
content.

Texts are UTF-8, up to 16,384 bytes (longer files are cut, on a character boundary). With no file,
the server sends a short default naming the server. The client converts to what the game shows.
**The lobby screens:** kind 4, id 0 is the picture for the lobby's
two big screens, a GIM (up to 256 KiB): 256 × 256, 8-bit indexed (format 5), swizzled (pixel
order 1), its 256-colour RGBA palette after it. Rows 0-127 and colours 0-127 are the right
screen's (the first the game draws), rows 128-255 and colours 128-255 the left's. The client
gives it to the game as the answer to the lobby's picture request (infra sub 25) and, while the
game draws the screens, moves each screen's v into its half. An empty item: no pictures (the
client answers with its transparent 256 × 128 picture and the game's board shows). A change is
announced with CONTENT_CHANGED kind 4; the client fetches it again. Kind 3 (the list, for
rotation and more frames) is empty for now. A server without this answers kind 4 with
RESULT (not found); the client then uses its transparent picture, so no version change.

### 4.6 Announcements

**ANNOUNCE** `0x70` S->C, channel 0, to every player past the handshake:

| Field | Type |
| --- | --- |
| flags | u8 (0) |
| colour | u32, 0xRRGGBB |
| time on screen | u16, ms (the server sends 8,000-14,000: longer text, longer; the client keeps it within 3,000-30,000) |
| text | str ≤ 127, printable ASCII (the server converts: accents dropped, other characters `?`, one line) |

The client draws it at the top of the screen in the port's own overlay (`port/host/notice.c`),
not in the game. A client that does not know the type ignores it, so it needed no new version.

### 4.7 Rates

**RATES** `0x71` S->C, channel 0: the server's rates, sent to each player right after `WELCOME` and to every player past the handshake whenever the
owner changes them.

| Field | Type |
| --- | --- |
| flags | u8 (0) |
| count | u8 (5) |
| rates | count × u32, thousandths: 1,000 is the game as made, 0-100,000 |

In order: experience, drop rate, rare drops, meseta, type points. A client reads the ones it knows
and keeps 1,000 for any the server did not send; a later server may send more. The client uses
them only while it is connected: before the first `RATES` and after a disconnect every rate is
1,000, so offline play is never changed. A client that does not know the type ignores it (no new
version). Where the game applies each one: `docs/server-admin.md`, "Rates".

### 4.8 Mail (the game's Simple Mail)

Mail is addressed by **user number**, so it reaches a player in any room
or in none. The server does not read it: the mail is opaque bytes, with checked length.

**MAIL_SEND** `0x48` C->S: req (0: no RESULT wanted), u8 n (1-3), n × u32 user number, blob mail
(1-512 bytes). RESULT: 0 ok, 1 bad request (no recipient, more than 3, empty or too long), 11 too
many (more than 10 mails a minute from one player). A recipient named twice gets one copy.

**EV_MAIL** `0x49` S->C, channel 0: u32 from (the sender's user number, set by the server), str the
sender's online id, u64 sent (ms since 1970), blob mail.

A recipient who is online gets it at once. One who is not gets it after `WELCOME` at their next
login, also after the server restarts: held mail is kept in `mail.txt` in the server's data folder
(written about 2 seconds after each change, so a crash loses at most those seconds; delivered mail
leaves the file), at most 8 per recipient (their oldest goes first) and 4 × max players in all.

How the game uses it [traced; `port/host/online/online_http.c`]: sending a Simple Mail is infra
sub 10 (at most 376 bytes, cut to the text: +8 the sender's user number, +28/+32/+36 up to three
recipients, and from +32 the 344-byte record the recipient keeps: +8 the sender's user number,
+20 the sender's data, +84 the text's length, +88 the text, UTF-16). The client sends that record
as the mail. The game learns of new mail from sub 133 packets in any answer (the client adds one
per mail waiting, so within the game's 60-second check-in), or from the answer to Check Mail
(sub 21: the oldest mail, or result 4081, the game's quiet "nothing", when there is none). The
inbox screen refreshes when the player presses Check Mail.

### 4.9 Partner cards

In a party the game swaps partner cards by itself on the stream
sockets. In the lobby it uses its server: the sender uploads its card and a comment (infra subs 26
and 27), tells the recipient by a room message, and the recipient asks for the sender's card
(sub 28, the sender's user number at +28). The client must answer at once, so the card travels
first:

**CARD_SET** `0x4A` C->S: blob card (1-512 bytes), blob comment (≤ 256). No answer. The server
forwards it to every other member of the sender's current room, on channel 0, so it arrives
before the game's room message about it. A player in no room: dropped (out of scope). More than
20 a minute from one player: dropped. Nothing is kept on the server.

**EV_CARD** `0x4B` S->C, channel 0: u32 from (the sender's user number), blob card, blob comment.
The client keeps the last 16 senders' cards and answers sub 28 with the card, then the comment
right after the card's own length (228 + 2 × the two text lengths in bits 20-25 and 14-19 of the
card's word at +224); a card it does not have gets result 4081. The game then handles it as it
does a party member's card.

### 4.10 Commands typed in the game's chat

Since version 2. Players with a moderator or admin account run the
console's commands (`docs/server-admin.md` "Commands") from the game's own chat.

**COMMAND** `0x0A` C->S: u32 req, str the line (≤ 255, ASCII, starting with `/`).
**COMMAND_REPLY** `0x0B` S->C: u32 req, u8 1 done / 0 not, str the answer (≤ 255, one line: the
server shortens lists, for example `/players` gives the count and the first 8).

How the client gets the line [traced: the game's text keyboard finishes with 0x089A5E04(kb, 1);
for chat its confirm callback (kb+364) is 0x089A2CBC, which sends the UTF-16 text at *(kb+300) as
chat through 0x08B83BC0]: while connected to our server, a chat line that starts with `/` is sent
as COMMAND and the keyboard's OK becomes a cancel, so the line is never sent as chat: no other
player sees it, in the lobby or in a party. It works wherever the chat keyboard opens. The answer
shows at the top of the screen (the port's overlay), green when done, orange when not, for the
sender only. A player without a role gets "Not allowed" (the line is still not shown as chat), and
the server keeps no audit entry for it (only a log line). Every command a moderator or admin runs
writes an audit entry naming the account (`<account> (in game)`), with a typed password masked.

### 4.11 Movement updates

**MOVEMENT** `0x72` S->C, channel 0:
sent to each player right after `WELCOME` (after `RATES`).

| Field | Type |
| --- | --- |
| flags | u8 (0) |
| max_rate | u8: the most movement updates a second each player sends; 0 = no limit from the server |

A walking player's position still goes to the others as the game's own 20-byte room datagram (the
current position and a straight-line guess 0.75 s ahead). Our client sends it when the others'
guess has drifted from the real position (`docs/movement.md`) instead of only every 0.75 s, at most
`min(its own movement_max_rate, max_rate)` a second. The datagrams are unchanged, so this is not a
new protocol version; an older client ignores MOVEMENT and sends every 0.75 s.

### 4.12 The item spawner

An admin drops an item at a player's feet
(`/drop`, the server window's Item spawner page, `p2s_drop`).

**DROP** `0x73` S->C, channel 0: u32 req (not 0), u8 flags (0), u32 the item code (its 4 bytes in
order, the first in the top byte). The server sends it only to a player in a party room (a
mission); one waits at a time, a newer one replaces it.

**DROP_RESULT** `0x74` C->S: u32 req, u8 result (0 dropped, 1 not in a field, 2 no such item, 3 the
game made no item), str detail (≤ 255, may be empty). The server writes the answer to its log and
audit log (action `drop`) and, when the drop came from a command typed in the game, sends that
admin a `COMMAND_REPLY` with req 0. No answer within 10 s (an older client, or the player left):
"not dropped".

The client makes the item with the game's own enemy drop at the player's position, the roll
giving the admin's item (`port/host/online/online_drops.c`), so the item is normal and the
party sees it like any drop (the game's own drop message). Both types may be ignored by an older
client: no new version.

### 4.13 Drop tables

The server's changes to the game's drop
tables (`/droptable`, the server window's Drop tables page; `docs/server-admin.md` "Drop tables").

**TABLES** `0x75` S->C, channel 0: u8 flags (1: the first message of a set: forget the rows held
so far), u16 count, then count x {u16 table (the file's number in the game's
`su_ItemAreaDrop.pac`, 0-709), u8 kind (1 own item, 2 enemy, 3 area item, 4 object), u16 row, the
row's bytes as the game holds them (16, 42, 24 or 72 bytes)}. Only the rows that differ from the
game's are sent. The server sends the whole set after WELCOME when it has any, and again to
every player whenever a row changes; a set too big for one message (24 KB) continues in more
messages with flags 0. An empty set (count 0, flags 1) means "the game's own tables".

The client writes the rows over the game's own tables when an area's tables are in use, and puts
the game's bytes back when the set changes or it leaves the server
(`port/host/online/online_drops.c`). Every player gets the same set, so whichever game rolls a
drop (the one that processed the kill) uses the server's tables. An older client ignores TABLES
and keeps the game's tables: no new version.

---

## 5. Versioning

- `PO_VERSION` (3) changes whenever any message's layout or meaning changes. 1: the first; 2: accounts (HELLO and WELCOME gained fields; CHALLENGE, AUTH, COMMAND, COMMAND_REPLY); 3: HELLO reports the game's plugins (4.1).
- The server accepts only its own version and refuses others with a text the player can read,
  saying which side to update. The game words that text itself from REFUSE's version field (and
  its own), so an old game shows the right message on any later server: "This server needs a newer
  version of InfinityPlus1 (protocol 3; your game has 2). Update your game.", or, on an older
  server, that its operator needs to update it.
- **Frozen, in every version:** the version check is the first thing both sides exchange. HELLO
  always starts with u8 type `0x01`, the 4-byte magic and u16 version; REFUSE is always u8 type,
  u16 code, u16 the server's version, str text; `PO_E_VERSION` is always 20. A later version may
  change anything after those fields, never them.
- For a test of the message, a game started with `PSP2I_TEST_PROTOCOL=<n>` in its environment
  claims protocol n.
- Types `0x70-0x7F` are for the server's extras: `0x70` ANNOUNCE (4.6), `0x71` RATES (4.7), `0x72` MOVEMENT (4.11), `0x73` DROP and `0x74` DROP_RESULT (4.12), `0x75` TABLES (4.13); the rest are free.
- A new message type that a client may ignore (like ANNOUNCE) does not change the version; a
  client ignores types it does not know.

## 6. The server's settings

`Plus1_server.ini` (or `--config FILE`), `key = value`, `#` comments:

| Key | Default | Range |
| --- | --- | --- |
| `port` | 29001 | 1-65535 (UDP) |
| `bind` | (every address) | an IP address or name |
| `name` | InfinityPlus1 Server | ≤ 63 bytes (ASCII: the game's font shows it) |
| `max_players` | 100 | 1-4000 |
| `spare_slots` | 16 | 1-256 (players + spare slots ≤ 4095: fewer spare slots are kept above that) |
| `lobby_rooms`, `lobby_room_size` | 32, 12 | 0-2000, 2-64 |
| `party_rooms`, `party_room_size` | 0 (as many as `max_players`), 4 | 0-4000, 2-64 |
| `other_rooms` | 16 | 0-4000 |
| `handshake_ms`, `timeout_ms` | 10000, 15000 | 500-120000, 1000-120000 |
| `health_s` | 60 | 0 (none)-86400 |
| `ip_sessions`, `ip_connects_per_minute` | 4, 20 | 0 (off)-4095, 0-100000 |
| `msg_rate`, `msg_burst` | 50, 200 | 0 (off)-100000, 1-1000000 |
| `relay_rate`, `relay_burst` | 2000, 4000 | 0 (off)-1000000, 1-10000000 |
| `flood_drops`, `cooldown_s` | 100, 60 | 0 (never drop)-1000000, 0-86400 |
| `chat_lines`, `chat_seconds` | 5, 5 | 0 (off)-1000, 1-3600 |
| `exempt_loopback` | 1 | 0 or 1 (`docs/server-admin.md`, "Protection") |
| `movement_max_rate` | 10 | 0 (no limit: each player's own)-30, at least 2 (4.11; `docs/server-admin.md`, "How many players") |
| `lan` | off | on or off: LAN party, the server answers games looking for a server (7) |
| `discovery_port` | the game port - 1 (29000) | 1-65535 (UDP), not the game port |
| `data` | server_data | the data folder: `terms.txt`, `notices.txt` (and the screens), `bans.txt`, `rates.txt`, `accounts.txt`, `audit.log`, `admin_inbox/` (`docs/server-admin.md`) |
| `accounts`, `signups` | off, on | off, optional, required; on or off (`docs/server-admin.md`, "Accounts") |
| `plugins` | allow | allow, refuse, whitelist (the hashes in `plugins_whitelist.txt`; `docs/server-admin.md`, "Plugins") |
| `login_fails_per_address`, `login_fails_per_account`, `login_wait_minutes` | 10, 5, 15 | 0 (no limit)-100000, 0-100000, 1-1440 |
| `signups_per_hour`, `login_iterations` | 3, 100000 | 0 (no limit)-100000 per address, 10000-10000000 |

Command-line options override the file: `--port`, `--bind`, `--max-players`, `--lobby-rooms`,
`--health`, `--data`, `--config`, `--verbose`.

**The health line.** Every `health_s` seconds the log gets one line: players and connections,
rooms of each class, messages and kilobytes per second in and out, the
process's CPU (percent of one core) and memory, and the counts of dropped packets (malformed,
before the handshake, out of scope, spoofed) and refusals, and the protection counters (connections
refused by the address limits, messages over a rate limit, flooders dropped, cool-downs, chat lines
dropped). The same counters are in the library's
`p2s_get_status()`.

**Scale.** Every table is sized from these settings at start. Per packet, the server's work is
proportional to the room it concerns: rooms, MACs, user numbers and online ids are found
through hash indexes. `server_load` measures it.

## 7. LAN discovery (LAN party)

A game whose server setting is `auto` (or `auto:<port>`) looks for a server on its own network
before it connects; a server with `lan = on` answers. This is plain UDP, outside ENet, on the
**discovery port** (default 29000: the game port minus one). Integers little-endian, str as in 3.

**REQUEST** (game -> broadcast), exactly **96 bytes**:

| Field | Type |
| --- | --- |
| magic | 4 bytes `P2ID` |
| kind | u8 1 |
| version | u16: the game's protocol version |
| nonce | u32: random, echoed by the answer |
| padding | zeros to 96 bytes |

**ANSWER** (server -> the request's address and port), at most 81 bytes:

| Field | Type |
| --- | --- |
| magic | 4 bytes `P2ID` |
| kind | u8 2 |
| version | u16: the server's protocol version |
| nonce | u32: the request's |
| game port | u16 (UDP, the ENet port to connect to; never 0) |
| players, max players | u16, u16 |
| server name | str ≤ 63 |

- The game sends the request to 127.0.0.1, to 255.255.255.255 and to each of its networks'
  broadcast addresses, three times 300 ms apart, and waits up to 1 s. It takes the first answer
  with its own protocol version; if only other versions answered, the first of those (the
  server's REFUSE then words the update message, 5). A server at one of the PC's own addresses
  is connected to through 127.0.0.1. Nothing answered: the game shows "No server answered on
  this network (LAN party)" and does not connect.
- The server reads the socket in every service round without blocking. It answers only a request
  of exactly 96 bytes from a home-network address (10/8, 172.16/12, 192.168/16, 169.254/16,
  127/8), at most 50 answers a second, and ignores everything else. Since a request is always
  larger than any answer, the port cannot amplify traffic. The game likewise takes answers only
  from those addresses and only with its nonce.
- The discovery socket listens on every address of the PC (broadcasts reach no other), whatever
  `bind` says. A discovery port that cannot open (in use, or equal to the game port) is logged;
  the game server runs on without discovery.
- A new message here would change the version only if it changed the request's or the answer's
  first fields (magic, kind, version, nonce), which are frozen.
