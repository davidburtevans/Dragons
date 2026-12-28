package com.jackrabbit.apppin;

import java.io.InputStream;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.NetworkInterface;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

/* Finds the Dragon Lair on this Wi-Fi without needing the name dragonlair.local, which many phones and routers can't look up.
   It tries the addresses it was given first, then asks every address on the phone's own network whether it is the lair. */
final class LairFinder {

    private LairFinder() {}

    /* Returns the lair's address (like 192.168.1.50), or null */
    static String find(List<String> first, List<String> nets, int port) throws InterruptedException {
        String ip = firstLair(first, port, 2500, 4500);
        // the lair can be slow to answer while it saves power, so go round twice
        for (int round = 0; ip == null && round < 2; round++) {
            List<String> all = new ArrayList<>();
            for (String net : nets) for (int i = 1; i < 255; i++) all.add(net + i);
            ip = firstLair(all, port, 1200, 8000);
        }
        return ip;
    }

    /* The phone's own home networks, as "192.168.1." (mobile data and VPN connections are left out) */
    static List<String> networks() {
        Set<String> nets = new LinkedHashSet<>();
        try {
            for (NetworkInterface n : Collections.list(NetworkInterface.getNetworkInterfaces())) {
                String name = n.getName();
                if (!n.isUp() || n.isLoopback() || n.isPointToPoint() || name.startsWith("rmnet") || name.startsWith("ccmni") || name.startsWith("tun")) continue;
                for (InetAddress a : Collections.list(n.getInetAddresses())) {
                    if (!(a instanceof Inet4Address) || !a.isSiteLocalAddress()) continue;
                    String s = a.getHostAddress();
                    nets.add(s.substring(0, s.lastIndexOf('.') + 1));
                }
            }
        } catch (java.net.SocketException | NullPointerException e) {
            // no network at all
        }
        return new ArrayList<>(nets);
    }

    private static String firstLair(List<String> hosts, int port, int connectMs, int allMs) throws InterruptedException {
        if (hosts.isEmpty()) return null;
        AtomicReference<String> found = new AtomicReference<>();
        ExecutorService pool = Executors.newFixedThreadPool(Math.min(64, hosts.size()));
        for (String h : hosts) {
            pool.execute(() -> {
                if (found.get() != null) return;
                String ip = check(h, port, connectMs);
                if (ip != null) found.compareAndSet(null, ip);
            });
        }
        pool.shutdown();
        long end = System.nanoTime() + allMs * 1000000L;
        while (found.get() == null && System.nanoTime() < end && !pool.awaitTermination(50, TimeUnit.MILLISECONDS)) {
            // keep waiting
        }
        pool.shutdownNow();
        return found.get();
    }

    /* Is the Dragon Lair's own web page at this address? */
    private static String check(String host, int port, int connectMs) {
        try (Socket s = new Socket()) {
            InetAddress a = InetAddress.getByName(host);
            s.connect(new InetSocketAddress(a, port), connectMs);
            s.setSoTimeout(2500);
            s.getOutputStream().write(("GET / HTTP/1.1\r\nHost: " + a.getHostAddress() + "\r\nConnection: close\r\n\r\n").getBytes(StandardCharsets.US_ASCII));
            InputStream in = s.getInputStream();
            StringBuilder page = new StringBuilder();
            byte[] buf = new byte[1024];
            int n;
            while (page.length() < 4096 && (n = in.read(buf)) > 0) {
                page.append(new String(buf, 0, n, StandardCharsets.ISO_8859_1));
                if (page.indexOf("<title>Dragon Lair</title>") >= 0) return a.getHostAddress();
            }
        } catch (java.io.IOException | RuntimeException e) {
            // nothing there, or something else
        }
        return null;
    }
}
