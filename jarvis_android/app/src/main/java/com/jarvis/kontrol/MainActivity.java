package com.jarvis.kontrol;

import android.Manifest;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.app.AlertDialog;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.bluetooth.le.BluetoothLeScanner;
import android.bluetooth.le.ScanCallback;
import android.bluetooth.le.ScanRecord;
import android.bluetooth.le.ScanResult;
import android.bluetooth.le.ScanSettings;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Typeface;
import android.net.nsd.NsdManager;
import android.net.nsd.NsdServiceInfo;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelUuid;
import android.text.Editable;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.inputmethod.EditorInfo;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.GridLayout;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.net.URLEncoder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.UUID;

/**
 * JARVIS Kontrol
 *  - Wi-Fi Kurulum: Bluetooth ile karta baglanir, aglari listeler, secilen agin sifresini gonderir.
 *  - Canli Log: kartin IP adresinden Seri Monitor ciktisini izler, hazir komutlar ve soru gonderir.
 */
@SuppressLint("MissingPermission")
public class MainActivity extends Activity {

    // Kartla ayni UUID'ler (jarvis_esp32/blesetup.h)
    static final UUID SVC = UUID.fromString("a7f3c2e0-5b1d-4c8e-9f2a-1d3b5e7c9a01");
    static final UUID NETS = UUID.fromString("a7f3c2e0-5b1d-4c8e-9f2a-1d3b5e7c9a02");
    static final UUID CRED = UUID.fromString("a7f3c2e0-5b1d-4c8e-9f2a-1d3b5e7c9a03");
    static final UUID STAT = UUID.fromString("a7f3c2e0-5b1d-4c8e-9f2a-1d3b5e7c9a04");
    static final UUID CCCD = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");

    static final int BG = 0xFF0B1117, PANEL = 0xFF13212B, ACCENT = 0xFF1D9BC4, TEXT = 0xFFCFE8EF,
            DIM = 0xFF7A929C, OK = 0xFF4CC38A, BAD = 0xFFE5736B;
    static final int REQ_PERM = 1;
    static final int LOG_MAX_CHARS = 80000;

    final Handler ui = new Handler(Looper.getMainLooper());
    SharedPreferences sp;

    // arayuz
    Button tabSetup, tabLog, findBtn, rescanBtn, connectBtn;
    LinearLayout setupPanel, logPanel;
    TextView setupStatus, connState, logView;
    ListView netList;
    ArrayAdapter<String> netAdapter;
    final List<JSONObject> nets = new ArrayList<>();
    EditText ipEdit, cmdEdit;
    ScrollView logScroll;

    // Bluetooth
    BluetoothAdapter bt;
    BluetoothLeScanner scanner;
    BluetoothGatt gatt;
    BluetoothGattCharacteristic chNets, chCred, chStat;
    boolean scanning;

    // canli log
    volatile boolean polling;
    volatile long logPos = 0;
    String pollIp = "";
    volatile int pollGen = 0;
    boolean resumePolling;

    // ------------------------------------------------------------------ arayuz
    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        sp = getSharedPreferences("jarvis", MODE_PRIVATE);
        BluetoothManager bm = (BluetoothManager) getSystemService(BLUETOOTH_SERVICE);
        bt = bm != null ? bm.getAdapter() : null;

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(BG);
        root.setPadding(dp(14), dp(14), dp(14), dp(10));
        root.setFitsSystemWindows(true);

        TextView title = new TextView(this);
        title.setText("JARVIS Kontrol");
        title.setTextColor(ACCENT);
        title.setTextSize(22);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);

        LinearLayout tabs = row();
        tabSetup = button("Wi-Fi Kurulum", v -> showTab(false));
        tabLog = button("Canlı Log", v -> showTab(true));
        tabs.addView(tabSetup, weight());
        tabs.addView(tabLog, weight());
        root.addView(tabs);

        setupPanel = buildSetupPanel();
        logPanel = buildLogPanel();
        root.addView(setupPanel, new LinearLayout.LayoutParams(-1, 0, 1));
        root.addView(logPanel, new LinearLayout.LayoutParams(-1, 0, 1));
        setContentView(root);

        String ip = sp.getString("ip", "");
        ipEdit.setText(ip);
        showTab(!ip.isEmpty());
        if (!ip.isEmpty()) startPolling();
    }

    LinearLayout buildSetupPanel() {
        LinearLayout p = new LinearLayout(this);
        p.setOrientation(LinearLayout.VERTICAL);

        TextView help = text("1) JARVIS kurulum modunda olmalı: Wi-Fi bulamazsa kendiliğinden geçer, ya da "
                + "\"Canlı Log\" sekmesinden \"Wi-Fi değiştir\"e dokunun. Kartın LED'i yavaşça yanıp söner.\n"
                + "2) \"JARVIS'i bul\"a dokunun, listeden ağı seçin, şifreyi girin.", DIM, 13);
        help.setPadding(0, dp(10), 0, dp(10));
        p.addView(help);

        LinearLayout r = row();
        findBtn = button("JARVIS'i bul", v -> findJarvis());
        rescanBtn = button("Ağları yenile", v -> rescan());
        rescanBtn.setEnabled(false);
        r.addView(findBtn, weight());
        r.addView(rescanBtn, weight());
        p.addView(r);

        setupStatus = text("Hazır.", TEXT, 15);
        setupStatus.setPadding(0, dp(10), 0, dp(8));
        p.addView(setupStatus);

        netList = new ListView(this);
        netAdapter = new ArrayAdapter<String>(this, android.R.layout.simple_list_item_1, new ArrayList<>()) {
            @Override
            public View getView(int pos, View cv, android.view.ViewGroup parent) {
                TextView t = (TextView) super.getView(pos, cv, parent);
                t.setTextColor(TEXT);
                t.setTextSize(16);
                return t;
            }
        };
        netList.setAdapter(netAdapter);
        netList.setOnItemClickListener((a, v, pos, id) -> pickNetwork(pos));
        p.addView(netList, new LinearLayout.LayoutParams(-1, 0, 1));
        return p;
    }

    LinearLayout buildLogPanel() {
        LinearLayout p = new LinearLayout(this);
        p.setOrientation(LinearLayout.VERTICAL);
        p.setPadding(0, dp(8), 0, 0);

        LinearLayout r = row();
        ipEdit = edit("Kartın IP adresi (ör. 192.168.1.108)");
        ipEdit.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        connectBtn = button("Bağlan", v -> {
            if (polling) stopPolling(); else startPolling();
        });
        r.addView(ipEdit, weight());
        r.addView(button("Bul", v -> discoverIp(true)));
        r.addView(connectBtn);
        p.addView(r);

        connState = text("Bağlı değil", DIM, 12);
        connState.setPadding(dp(2), dp(4), 0, dp(4));
        p.addView(connState);

        // Seri Monitor'deki hazir komutlar
        GridLayout g = new GridLayout(this);
        g.setColumnCount(3);
        addCmd(g, "Durum", "/durum");
        addCmd(g, "Fotoğraf", "/foto");
        addCmd(g, "Hoparlör testi", "/test");
        addCmd(g, "Servisleri aç", "/hazirla");
        addCmd(g, "Hafızayı sil", "/sifirla");
        addCmd(g, "Yardım", "/yardim");
        addGrid(g, button("Ses seviyesi…", v -> askNumber("Ses seviyesi (0-100)", "60", n -> sendCmd("/ses " + n))));
        addGrid(g, button("Servis atla…", v -> askNumber("Atlanacak servis numarası (Durum listesinden)", "1",
                n -> sendCmd("/atla " + n))));
        addCmd(g, "Mikrofon testi", "/mic 5");
        addGrid(g, button("Wi-Fi değiştir", v -> new AlertDialog.Builder(this)
                .setTitle("Wi-Fi değiştir")
                .setMessage("JARVIS yeniden başlayıp Bluetooth kurulum moduna geçecek. Sonra \"Wi-Fi Kurulum\" "
                        + "sekmesinden yeni ağı seçin.")
                .setPositiveButton("Geç", (d, w) -> {
                    sendCmd("/wifi");
                    ui.postDelayed(() -> { showTab(false); findJarvis(); }, 6000);
                })
                .setNegativeButton("Vazgeç", null).show()));
        addGrid(g, button("Logu temizle", v -> logView.setText("", TextView.BufferType.EDITABLE)));
        p.addView(g);

        logView = text("", TEXT, 11);
        logView.setTypeface(Typeface.MONOSPACE);
        logView.setTextIsSelectable(true);
        logView.setText("", TextView.BufferType.EDITABLE);
        logScroll = new ScrollView(this);
        logScroll.setBackground(box(0xFF070C10));
        logScroll.setPadding(dp(8), dp(6), dp(8), dp(6));
        logScroll.addView(logView);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, 0, 1);
        lp.topMargin = dp(6);
        p.addView(logScroll, lp);

        LinearLayout c = row();
        cmdEdit = edit("Komut ya da JARVIS'e soru");
        cmdEdit.setImeOptions(EditorInfo.IME_ACTION_SEND);
        cmdEdit.setSingleLine(true);
        cmdEdit.setOnEditorActionListener((v, a, e) -> { sendTyped(); return true; });
        c.addView(cmdEdit, weight());
        c.addView(button("Gönder", v -> sendTyped()));
        p.addView(c);
        return p;
    }

    void showTab(boolean log) {
        setupPanel.setVisibility(log ? View.GONE : View.VISIBLE);
        logPanel.setVisibility(log ? View.VISIBLE : View.GONE);
        tabSetup.setAlpha(log ? 0.55f : 1f);
        tabLog.setAlpha(log ? 1f : 0.55f);
    }

    // ------------------------------------------------------------------ Bluetooth: Wi-Fi kurulumu
    String[] neededPerms() {
        if (Build.VERSION.SDK_INT >= 31)
            return new String[]{Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT};
        return new String[]{Manifest.permission.ACCESS_FINE_LOCATION};
    }

    boolean hasPerms() {
        for (String p : neededPerms())
            if (checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED) return false;
        return true;
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] perms, int[] res) {
        super.onRequestPermissionsResult(code, perms, res);
        if (code != REQ_PERM) return;
        if (hasPerms()) findJarvis();
        else setStatus("Bluetooth izni verilmedi. Ayarlar > Uygulamalar > JARVIS Kontrol > İzinler'den açın.", BAD);
    }

    void findJarvis() {
        if (bt == null) { setStatus("Bu telefonda Bluetooth yok.", BAD); return; }
        if (!hasPerms()) { requestPermissions(neededPerms(), REQ_PERM); return; }
        if (!bt.isEnabled()) {
            setStatus("Bluetooth kapalı, açın ve tekrar deneyin.", BAD);
            startActivity(new Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE));
            return;
        }
        closeGatt();
        scanner = bt.getBluetoothLeScanner();
        if (scanner == null) { setStatus("Bluetooth hazır değil, tekrar deneyin.", BAD); return; }
        nets.clear();
        netAdapter.clear();
        scanning = true;
        setStatus("JARVIS aranıyor… (kart kurulum modunda olmalı)", TEXT);
        ScanSettings st = new ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build();
        scanner.startScan(null, st, scanCb);
        ui.postDelayed(scanTimeout, 20000);
    }

    final Runnable scanTimeout = () -> {
        if (!scanning) return;
        stopScan();
        setStatus("JARVIS bulunamadı. Kart kurulum modunda mı (LED yavaş yanıp sönüyor mu)? "
                + (Build.VERSION.SDK_INT < 31 ? "Android 11 ve öncesinde Konum da açık olmalı." : ""), BAD);
    };

    void stopScan() {
        if (scanning && scanner != null) {
            try { scanner.stopScan(scanCb); } catch (Exception ignored) { }
        }
        scanning = false;
        ui.removeCallbacks(scanTimeout);
    }

    final ScanCallback scanCb = new ScanCallback() {
        @Override
        public void onScanResult(int type, ScanResult r) {
            if (!scanning) return;
            ScanRecord rec = r.getScanRecord();
            boolean match = rec != null && rec.getServiceUuids() != null && rec.getServiceUuids().contains(new ParcelUuid(SVC));
            String name = rec != null ? rec.getDeviceName() : null;
            if (!match && !"JARVIS".equals(name)) return;
            stopScan();
            setStatus("JARVIS bulundu, bağlanılıyor…", TEXT);
            BluetoothDevice d = r.getDevice();
            gatt = d.connectGatt(MainActivity.this, false, gattCb, BluetoothDevice.TRANSPORT_LE);
        }

        @Override
        public void onScanFailed(int err) {
            scanning = false;
            setStatus("Bluetooth taraması başlamadı (hata " + err + "). Bluetooth'u kapatıp açın.", BAD);
        }
    };

    final BluetoothGattCallback gattCb = new BluetoothGattCallback() {
        @Override
        public void onConnectionStateChange(BluetoothGatt g, int status, int state) {
            if (state == BluetoothProfile.STATE_CONNECTED) {
                setStatus("Bağlandı, hazırlanıyor…", TEXT);
                g.requestMtu(247);  // uzun sifreler tek parcada gitsin
            } else if (state == BluetoothProfile.STATE_DISCONNECTED) {
                g.close();
                if (g == gatt) {
                    gatt = null;
                    chNets = chCred = chStat = null;
                    ui.post(() -> rescanBtn.setEnabled(false));
                }
            }
        }

        @Override
        public void onMtuChanged(BluetoothGatt g, int mtu, int status) { g.discoverServices(); }

        @Override
        public void onServicesDiscovered(BluetoothGatt g, int status) {
            BluetoothGattService s = g.getService(SVC);
            if (s == null) { setStatus("Bu cihaz JARVIS kurulum servisi sunmuyor.", BAD); g.disconnect(); return; }
            chNets = s.getCharacteristic(NETS);
            chCred = s.getCharacteristic(CRED);
            chStat = s.getCharacteristic(STAT);
            g.setCharacteristicNotification(chStat, true);
            BluetoothGattDescriptor d = chStat.getDescriptor(CCCD);
            if (d != null) writeDesc(g, d, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);
            else g.readCharacteristic(chNets);
        }

        @Override
        public void onDescriptorWrite(BluetoothGatt g, BluetoothGattDescriptor d, int status) {
            g.readCharacteristic(chNets);
        }

        @Override
        public void onCharacteristicRead(BluetoothGatt g, BluetoothGattCharacteristic c, byte[] v, int status) {
            onRead(c, v);
        }

        @Override
        @SuppressWarnings("deprecation")
        public void onCharacteristicRead(BluetoothGatt g, BluetoothGattCharacteristic c, int status) {
            if (Build.VERSION.SDK_INT < 33) onRead(c, c.getValue());
        }

        @Override
        public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c, byte[] v) {
            if (STAT.equals(c.getUuid())) onStatus(new String(v, StandardCharsets.UTF_8));
        }

        @Override
        @SuppressWarnings("deprecation")
        public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c) {
            if (Build.VERSION.SDK_INT < 33 && STAT.equals(c.getUuid()))
                onStatus(new String(c.getValue(), StandardCharsets.UTF_8));
        }
    };

    void onRead(BluetoothGattCharacteristic c, byte[] v) {
        if (v == null) return;
        String s = new String(v, StandardCharsets.UTF_8);
        if (NETS.equals(c.getUuid())) showNetworks(s);
        else if (STAT.equals(c.getUuid())) onStatus(s);
    }

    void showNetworks(String json) {
        ui.post(() -> {
            nets.clear();
            netAdapter.clear();
            try {
                JSONArray a = new JSONArray(json);
                for (int i = 0; i < a.length(); i++) {
                    JSONObject o = a.getJSONObject(i);
                    nets.add(o);
                    int r = o.optInt("r");
                    String bars = r > -55 ? "▂▄▆█" : r > -67 ? "▂▄▆" : r > -78 ? "▂▄" : "▂";
                    netAdapter.add(o.optString("s") + "   " + bars + (o.optInt("k") == 1 ? "  🔒" : ""));
                }
            } catch (Exception e) {
                setStatus("Ağ listesi okunamadı.", BAD);
            }
            netAdapter.add("Başka ağ (adını elle yaz)…");
            rescanBtn.setEnabled(true);
            setStatus(nets.isEmpty() ? "JARVIS hiç ağ görmedi. \"Ağları yenile\"ye dokunun."
                    : "Bağlanacağı ağı seçin.", OK);
        });
    }

    void rescan() {
        if (gatt == null || chCred == null) { findJarvis(); return; }
        writeChar(chCred, "tara".getBytes(StandardCharsets.UTF_8));
        setStatus("JARVIS ağları tarıyor…", TEXT);
    }

    void pickNetwork(int pos) {
        if (pos >= nets.size()) { askManualNetwork(); return; }
        JSONObject o = nets.get(pos);
        String ssid = o.optString("s");
        if (o.optInt("k") == 0) {
            new AlertDialog.Builder(this).setTitle(ssid).setMessage("Şifresiz ağ. Bağlanılsın mı?")
                    .setPositiveButton("Bağlan", (d, w) -> sendCredentials(ssid, ""))
                    .setNegativeButton("Vazgeç", null).show();
        } else {
            askPassword(ssid);
        }
    }

    void askManualNetwork() {
        EditText name = edit("Ağ adı (SSID)");
        new AlertDialog.Builder(this).setTitle("Başka ağ").setView(pad(name))
                .setPositiveButton("İleri", (d, w) -> {
                    String s = name.getText().toString().trim();
                    if (!s.isEmpty()) askPassword(s);
                })
                .setNegativeButton("Vazgeç", null).show();
    }

    void askPassword(String ssid) {
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.VERTICAL);
        EditText pass = edit("Wi-Fi şifresi");
        pass.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        CheckBox show = new CheckBox(this);
        show.setText("Şifreyi göster");
        show.setOnCheckedChangeListener((c, on) -> {
            pass.setInputType(InputType.TYPE_CLASS_TEXT | (on ? InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD
                    : InputType.TYPE_TEXT_VARIATION_PASSWORD));
            pass.setSelection(pass.getText().length());
        });
        l.addView(pass);
        l.addView(show);
        new AlertDialog.Builder(this).setTitle(ssid).setView(pad(l))
                .setPositiveButton("Bağlan", (d, w) -> sendCredentials(ssid, pass.getText().toString()))
                .setNegativeButton("Vazgeç", null).show();
    }

    void sendCredentials(String ssid, String pass) {
        if (gatt == null || chCred == null) { setStatus("JARVIS bağlantısı koptu, tekrar \"JARVIS'i bul\".", BAD); return; }
        writeChar(chCred, (ssid + "\n" + pass).getBytes(StandardCharsets.UTF_8));
        setStatus("Bilgiler gönderildi, JARVIS \"" + ssid + "\" ağına bağlanıyor…", TEXT);
    }

    void onStatus(String s) {
        if (s.startsWith("ok ")) {
            String ip = s.substring(3).trim();
            sp.edit().putString("ip", ip).apply();
            setStatus("Bağlandı! JARVIS'in IP adresi: " + ip + ". Kart yeniden başlıyor…", OK);
            ui.postDelayed(() -> {
                closeGatt();
                ipEdit.setText(ip);
                showTab(true);
                logView.setText("", TextView.BufferType.EDITABLE);
                logPos = 0;
                startPolling();
            }, 1500);
        } else if (s.equals("baglaniyor")) {
            setStatus("JARVIS ağa bağlanıyor… (15 sn kadar)", TEXT);
        } else if (s.equals("hata")) {
            setStatus("JARVIS bağlanamadı: şifre yanlış olabilir ya da ağ uzakta. Tekrar deneyin.", BAD);
        } else if (s.equals("taraniyor")) {
            setStatus("JARVIS ağları tarıyor…", TEXT);
        } else if (s.equals("tarandi")) {
            if (gatt != null && chNets != null) gatt.readCharacteristic(chNets);
        }
    }

    void writeChar(BluetoothGattCharacteristic c, byte[] v) {
        if (Build.VERSION.SDK_INT >= 33) {
            gatt.writeCharacteristic(c, v, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT);
        } else {
            c.setWriteType(BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT);
            c.setValue(v);
            gatt.writeCharacteristic(c);
        }
    }

    void writeDesc(BluetoothGatt g, BluetoothGattDescriptor d, byte[] v) {
        if (Build.VERSION.SDK_INT >= 33) {
            g.writeDescriptor(d, v);
        } else {
            d.setValue(v);
            g.writeDescriptor(d);
        }
    }

    void closeGatt() {
        stopScan();
        if (gatt != null) {
            try { gatt.disconnect(); gatt.close(); } catch (Exception ignored) { }
            gatt = null;
        }
        chNets = chCred = chStat = null;
        if (rescanBtn != null) rescanBtn.setEnabled(false);
    }

    void setStatus(String s, int color) {
        ui.post(() -> { setupStatus.setText(s); setupStatus.setTextColor(color); });
    }

    // ------------------------------------------------------------------ Wi-Fi: canli log ve komutlar
    void startPolling() {
        String ip = ipEdit.getText().toString().trim().replace("http://", "").replaceAll("/+$", "");
        if (ip.isEmpty()) { toast("Önce kartın IP adresini yazın."); return; }
        if (!ip.equals(pollIp)) { logPos = 0; logView.setText("", TextView.BufferType.EDITABLE); }
        pollIp = ip;
        sp.edit().putString("ip", ip).apply();
        polling = true;
        connectBtn.setText("Durdur");
        setConn("Bağlanılıyor: " + ip + " …", DIM);
        final String target = ip;
        final int gen = ++pollGen;  // eski okuma is parcacigi kendiliginden durur
        new Thread(() -> pollLoop(target, gen), "log").start();
    }

    void stopPolling() {
        polling = false;
        connectBtn.setText("Bağlan");
        setConn("Bağlı değil", DIM);
    }

    void pollLoop(String ip, int gen) {
        boolean wasOk = false;
        int fails = 0;
        while (polling && gen == pollGen) {
            try {
                long from = logPos;
                HttpURLConnection c = (HttpURLConnection) new URL("http://" + ip + "/log?from=" + from).openConnection();
                c.setConnectTimeout(3000);
                c.setReadTimeout(6000);
                String nx = c.getHeaderField("X-Next");
                String body = readAll(c.getInputStream());
                c.disconnect();
                long next = nx != null ? Long.parseLong(nx.trim()) : from;
                if (next < from) {  // kart yeniden basladi: bastan oku
                    appendLog("\n──── JARVIS yeniden başladı ────\n");
                    logPos = 0;
                    continue;
                }
                logPos = next;
                fails = 0;
                if (!wasOk) { setConn("Bağlı: " + ip, OK); wasOk = true; }
                if (!body.isEmpty()) appendLog(body);
                Thread.sleep(body.length() >= 3900 ? 30 : 500);
            } catch (Exception e) {
                if (!polling) break;
                if (++fails == 2) ui.post(() -> discoverIp(false));  // IP degismis olabilir: agda ara
                wasOk = false;
                setConn("Bağlantı yok (" + ip + "): kart açık ve aynı Wi-Fi'de mi? Tekrar deneniyor…", BAD);
                try { Thread.sleep(2500); } catch (InterruptedException ignored) { }
            }
        }
    }

    // Kart kendini agda "jarvis" adiyla duyurur (mDNS, _http._tcp): IP'yi bulur.
    boolean discovering;

    @SuppressWarnings("deprecation")
    void discoverIp(boolean userAsked) {
        if (discovering) return;
        NsdManager nsd = (NsdManager) getSystemService(NSD_SERVICE);
        if (nsd == null) return;
        discovering = true;
        if (userAsked) setConn("JARVIS ağda aranıyor…", DIM);
        final NsdManager.DiscoveryListener[] ref = new NsdManager.DiscoveryListener[1];
        ref[0] = new NsdManager.DiscoveryListener() {
            @Override public void onStartDiscoveryFailed(String t, int e) { discovering = false; }
            @Override public void onStopDiscoveryFailed(String t, int e) { }
            @Override public void onDiscoveryStarted(String t) { }
            @Override public void onDiscoveryStopped(String t) { discovering = false; }
            @Override public void onServiceLost(NsdServiceInfo s) { }
            @Override
            public void onServiceFound(NsdServiceInfo s) {
                if (!s.getServiceName().toLowerCase().startsWith("jarvis")) return;
                nsd.resolveService(s, new NsdManager.ResolveListener() {
                    @Override public void onResolveFailed(NsdServiceInfo i, int e) { }
                    @Override
                    public void onServiceResolved(NsdServiceInfo i) {
                        if (i.getHost() == null) return;
                        String ip = i.getHost().getHostAddress();
                        try { nsd.stopServiceDiscovery(ref[0]); } catch (Exception ignored) { }
                        ui.post(() -> {
                            boolean changed = !ip.equals(ipEdit.getText().toString().trim());
                            ipEdit.setText(ip);
                            if (changed || !polling) { logPos = 0; startPolling(); }
                            if (changed) toast("JARVIS bulundu: " + ip);
                        });
                    }
                });
            }
        };
        nsd.discoverServices("_http._tcp", NsdManager.PROTOCOL_DNS_SD, ref[0]);
        ui.postDelayed(() -> {
            if (!discovering) return;
            try { nsd.stopServiceDiscovery(ref[0]); } catch (Exception ignored) { }
            discovering = false;
            if (userAsked) setConn("JARVIS ağda bulunamadı: kart açık ve aynı Wi-Fi'de mi?", BAD);
        }, 8000);
    }

    void appendLog(String s) {
        ui.post(() -> {
            boolean atBottom = logScroll.getScrollY() + logScroll.getHeight() >= logView.getHeight() - dp(40);
            Editable e = (Editable) logView.getText();
            e.append(s);
            if (e.length() > LOG_MAX_CHARS) e.delete(0, e.length() - LOG_MAX_CHARS);
            if (atBottom) logScroll.post(() -> logScroll.fullScroll(View.FOCUS_DOWN));
        });
    }

    void sendTyped() {
        String c = cmdEdit.getText().toString().trim();
        if (c.isEmpty()) return;
        cmdEdit.setText("");
        sendCmd(c);
    }

    void sendCmd(String cmd) {
        String ip = ipEdit.getText().toString().trim();
        if (ip.isEmpty()) { toast("Önce kartın IP adresini yazın."); return; }
        if (!polling) startPolling();
        new Thread(() -> {
            try {
                HttpURLConnection c = (HttpURLConnection) new URL("http://" + ip + "/cmd?c="
                        + URLEncoder.encode(cmd, "UTF-8")).openConnection();
                c.setConnectTimeout(3000);
                c.setReadTimeout(5000);
                int code = c.getResponseCode();
                c.disconnect();
                if (code == 503) toast("JARVIS meşgul, biraz sonra tekrar deneyin.");
                else if (code != 200) toast("Komut gönderilemedi (HTTP " + code + ")");
            } catch (Exception e) {
                toast("Komut gönderilemedi: JARVIS'e ulaşılamıyor.");
            }
        }).start();
    }

    static String readAll(InputStream in) throws Exception {
        ByteArrayOutputStream o = new ByteArrayOutputStream();
        byte[] b = new byte[4096];
        int n;
        while ((n = in.read(b)) > 0) o.write(b, 0, n);
        in.close();
        return o.toString("UTF-8");
    }

    void setConn(String s, int color) {
        ui.post(() -> { connState.setText(s); connState.setTextColor(color); });
    }

    @Override
    protected void onStart() {
        super.onStart();
        if (resumePolling) { resumePolling = false; startPolling(); }
    }

    @Override
    protected void onStop() {
        super.onStop();
        if (polling) { resumePolling = true; polling = false; }
    }

    @Override
    protected void onDestroy() {
        closeGatt();
        polling = false;
        super.onDestroy();
    }

    // ------------------------------------------------------------------ yardimcilar
    interface IntCb { void on(int n); }

    void askNumber(String title, String def, IntCb cb) {
        EditText e = edit("");
        e.setInputType(InputType.TYPE_CLASS_NUMBER);
        e.setText(def);
        e.setSelectAllOnFocus(true);
        new AlertDialog.Builder(this).setTitle(title).setView(pad(e))
                .setPositiveButton("Gönder", (d, w) -> {
                    try { cb.on(Integer.parseInt(e.getText().toString().trim())); } catch (Exception ignored) { }
                })
                .setNegativeButton("Vazgeç", null).show();
    }

    void addCmd(GridLayout g, String label, String cmd) { addGrid(g, button(label, v -> sendCmd(cmd))); }

    void addGrid(GridLayout g, View v) {
        GridLayout.LayoutParams lp = new GridLayout.LayoutParams(
                GridLayout.spec(GridLayout.UNDEFINED), GridLayout.spec(GridLayout.UNDEFINED, 1f));
        lp.width = 0;
        lp.setMargins(dp(2), dp(2), dp(2), dp(2));
        g.addView(v, lp);
    }

    Button button(String label, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextColor(0xFFFFFFFF);
        b.setTextSize(13);
        b.setBackground(box(PANEL));
        b.setPadding(dp(10), dp(8), dp(10), dp(8));
        b.setMinHeight(dp(42));
        b.setOnClickListener(l);
        return b;
    }

    TextView text(String s, int color, int sp) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextColor(color);
        t.setTextSize(sp);
        return t;
    }

    EditText edit(String hint) {
        EditText e = new EditText(this);
        e.setHint(hint);
        e.setHintTextColor(DIM);
        e.setTextColor(TEXT);
        e.setSingleLine(true);
        return e;
    }

    LinearLayout row() {
        LinearLayout r = new LinearLayout(this);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setPadding(0, dp(6), 0, 0);
        return r;
    }

    LinearLayout.LayoutParams weight() {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, -2, 1);
        lp.setMargins(dp(2), 0, dp(2), 0);
        return lp;
    }

    View pad(View v) {
        LinearLayout l = new LinearLayout(this);
        l.setPadding(dp(20), dp(8), dp(20), 0);
        l.addView(v, new LinearLayout.LayoutParams(-1, -2));
        return l;
    }

    GradientDrawable box(int color) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(dp(8));
        return d;
    }

    int dp(int v) { return Math.round(v * getResources().getDisplayMetrics().density); }

    void toast(String s) { ui.post(() -> Toast.makeText(this, s, Toast.LENGTH_SHORT).show()); }
}
