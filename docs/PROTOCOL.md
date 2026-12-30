# Protocol

UDP, port 45990 on the PC. Little endian. Every packet starts with `SAS1` and a type byte.
`name` is a length byte followed by UTF-8.

| Type | Direction | Contents | Meaning |
|---|---|---|---|
| 1 Discover | phone → broadcast | – | Who is there? |
| 2 Announce | PC → phone | server id u64, name | Reply to Discover |
| 3 Hello | phone → PC | token 16 bytes, name | Connect, then keep alive every second |
| 4 Status | PC → phone | server id u64, access u8, stream u32, name | Reply to Hello. Access: 0 waiting for approval, 1 denied, 2 streaming, 3 full |
| 5 Audio | PC → phone | stream u32, seq u32, 240 stereo frames of 16-bit PCM | 5 ms at 48 kHz. No samples means silence |
| 6 Nack | phone → PC | stream u32, count u8, seq u32 × count | Please resend these |
| 7 Bye | phone → PC | token | Disconnect |

- A PC sends audio only to tokens its user has approved, and drops a phone after 5 s without Hello.
- `stream` changes when the PC app restarts, which tells the phone to start afresh.
- Nothing is encrypted. The token stops casual listening; it does not protect against someone
  capturing traffic on the same network.
