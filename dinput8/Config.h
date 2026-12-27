#pragma once

// Optional switches read from dinput8-proxy.ini next to this DLL.
struct ProxyConfig {
    bool wmiShortcut = true;
    bool enumCache = true;
    bool filterJunk = true;
    bool logDevices = false;
};

const ProxyConfig& proxyConfig();
