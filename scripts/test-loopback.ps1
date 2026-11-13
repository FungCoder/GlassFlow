# Generate bounded local-only traffic for manual elevated ETW diagnostics.
$ErrorActionPreference = 'Stop'
foreach ($version in 4, 6) {
    $family = if ($version -eq 4) { [System.Net.Sockets.AddressFamily]::InterNetwork } else { [System.Net.Sockets.AddressFamily]::InterNetworkV6 }
    $address = if ($version -eq 4) { [System.Net.IPAddress]::Loopback } else { [System.Net.IPAddress]::IPv6Loopback }
    foreach ($protocol in 'Tcp', 'Udp') {
        $type = if ($protocol -eq 'Tcp') { [System.Net.Sockets.SocketType]::Stream } else { [System.Net.Sockets.SocketType]::Dgram }
        $protocolType = [System.Net.Sockets.ProtocolType]::$protocol
        $server = [System.Net.Sockets.Socket]::new($family, $type, $protocolType)
        $client = [System.Net.Sockets.Socket]::new($family, $type, $protocolType)
        $peer = $null
        try {
            $server.ReceiveTimeout = 1500
            $client.SendTimeout = 1500
            $server.Bind([System.Net.IPEndPoint]::new($address, 0))
            if ($protocol -eq 'Tcp') { $server.Listen(1) }
            $client.Connect($server.LocalEndPoint)
            $peer = if ($protocol -eq 'Tcp') { $server.Accept() } else { $server }
            $peer.ReceiveTimeout = 1500
            $payload = [byte[]]::new(4096)
            $buffer = [byte[]]::new(4096)
            for ($index = 0; $index -lt 100; $index++) {
                $sent = $client.Send($payload)
                $received = 0
                while ($received -lt $sent) { $received += $peer.Receive($buffer) }
            }
            Write-Host "$protocol IPv$version : $($payload.Length * 100) bytes sent locally"
        } finally {
            if ($peer -and $peer -ne $server) { $peer.Dispose() }
            $client.Dispose()
            $server.Dispose()
        }
    }
}
