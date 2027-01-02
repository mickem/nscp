---
icon: "📡"
modules: [CheckNet]
action: none
---
**`check_ping` no longer gets stuck when a timeout lands among other pings' replies.**
Nothing to do. With many pings running at once, a ping to a host that did not
answer could, rarely, never finish: the request got no answer, one thread ran
at 100% CPU until the agent was restarted, and the agent could not stop
cleanly, so the service manager had to kill it. It happened when the ping's
timeout fell between two echo replies meant for other pings; the check kept
trying to listen on the socket the timeout had just closed. The check now
stops listening once its socket is closed or reports an error. Present since
0.22.0.
