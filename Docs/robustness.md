# Robustness: viva ke notes

| Rubric | Code mein kahan | Kyun |
| --- | --- | --- |
| Return values checked | `main.c`, `state.c` (`log_err`) | Fail hone par error log ho, chupke se ghalat na chale |
| Khali / ghalat input | `feed()` in `main.c` | Khali line, binary bytes, bohat lambi line par `ERR`, crash nahi |
| Aadhi (split) line | `c->in` buffer | TCP message boundaries nahi rakhta |
| Client achanak band | `serve()`, `MSG_NOSIGNAL` | `SIGPIPE` se server na mare |
| Slow client | `client_send()` | Memory had mein rahe, baqi clients na rukein |
| fd khatam (`EMFILE`) | `accept_clients()` spare fd | epoll busy loop mein na phanse |
| Zombies | server `fork()` nahi karta | Child process hi nahi banta, is liye zombie nahi |
| Clean exit | `signalfd`, `eventfd`, `pthread_join` | `Ctrl+C` par tamam threads aur fds band |
| Race conditions | `state_lock()` | Do threads ek saath tables na badlein |

Sirf owner thread socket ko `close()` karta hai; baqi threads `shutdown()`
karte hain, warna fd number dobara use ho kar ghalat client ko data ja sakta hai.

`printf`/`fprintf` logging ke liye hain (system calls nahi); error log ka
return jaan boojh kar `(void)` kiya gaya hai.
