package cn.crossdesk.mobile;

import android.app.Activity;
import android.app.AlertDialog;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.text.Editable;
import android.text.InputType;
import android.text.TextUtils;
import android.text.TextWatcher;
import android.text.method.PasswordTransformationMethod;
import android.view.Gravity;
import android.view.View;
import android.widget.ArrayAdapter;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.HorizontalScrollView;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;

import static cn.crossdesk.mobile.MobileUi.*;

/** TeamViewer-inspired Torobyte Dispositivos page (Grupos, Favoritos, En línea, 2FA login). */
final class AddressBookPage {
    interface Host {
        void onConnectDevice(String deviceId, String savedPassword);
        default void onOpenChat(AddressBookClient.Device device) {}
        default void onAccountChanged() {}
    }

    private static final int MODE_GROUPS = 0;
    private static final int MODE_ALL = 1;
    private static final int MODE_FAVORITES = 2;
    private static final int MODE_ONLINE = 3;

    private final Activity activity;
    private final MobileUi ui;
    private final AddressBookClient client;
    private final Host host;

    private LinearLayout container;
    private List<AddressBookClient.Folder> folders = new ArrayList<>();
    private List<AddressBookClient.User> technicians = new ArrayList<>();
    private int viewMode = MODE_GROUPS;
    private long drilledFolderId = 0; // >0 when inside a specific company group
    private boolean searchVisible = false;
    private String searchQuery = "";
    private boolean loading = false;
    private boolean show2faField = false;
    private String savedUsernameDraft = "";
    private String errorBanner = "";

    AddressBookPage(Activity activity, MobileUi ui, AddressBookClient client, Host host) {
        this.activity = activity;
        this.ui = ui;
        this.client = client;
        this.host = host;
        if (client != null && !client.getCachedFolders().isEmpty()) {
            this.folders = new ArrayList<>(client.getCachedFolders());
        }
    }

    private static String tr(String es, String en) {
        return L10n.isEnglish() ? en : es;
    }

    void toggleSearch() {
        searchVisible = !searchVisible;
        if (!searchVisible) searchQuery = "";
        if (client.isLoggedIn()) renderAddressBook();
    }

    void showQuickAddMenu() {
        if (!client.isLoggedIn()) {
            toast(tr("Inicia sesión primero para agregar equipos.", "Sign in first to add devices."));
            return;
        }
        String[] opts = {
                tr("Agregar equipo", "Add device"),
                tr("Nueva empresa / grupo", "New company / group")
        };
        new AlertDialog.Builder(activity)
                .setTitle(tr("Agregar", "Add"))
                .setItems(opts, (d, which) -> {
                    if (which == 0) showDeviceDialog(null);
                    else showFolderDialog(null);
                })
                .show();
    }

    void renderInto(LinearLayout content) {
        this.container = content;
        if (!client.isLoggedIn()) {
            renderLogin();
        } else {
            renderAddressBook();
            refresh();
        }
    }

    void refreshNow() {
        if (client.isLoggedIn()) refresh();
    }

    private void renderLogin() {
        if (container == null) return;
        container.removeAllViews();

        LinearLayout wrap = ui.column();
        wrap.setPadding(ui.dp(18), ui.dp(18), ui.dp(18), ui.dp(24));
        container.addView(wrap);

        LinearLayout card = ui.column();
        card.setPadding(ui.dp(20), ui.dp(24), ui.dp(20), ui.dp(24));
        wrap.addView(ui.shadowCard(card, 18));

        ImageView logo = new ImageView(activity);
        BrandingCache.applyLogo(ctx, logo, R.drawable.torobyte_logo_light);
        logo.setScaleType(ImageView.ScaleType.FIT_CENTER);
        LinearLayout.LayoutParams lp = ui.size(190, 52);
        lp.gravity = Gravity.CENTER_HORIZONTAL;
        card.addView(logo, lp);
        ui.gap(card, 14);

        TextView title = ui.text(tr("Cuenta de Técnico", "Technician Account"), 20, true);
        title.setTextColor(TORO_NAVY);
        title.setGravity(Gravity.CENTER);
        card.addView(title);
        ui.gap(card, 6);
        TextView subtitle = ui.text(
                tr("Inicia sesión para ver tus empresas, grupos y equipos sincronizados con Torobyte Remoto.",
                   "Sign in to access your synced companies, groups and devices in Torobyte Remoto."),
                13, false);
        subtitle.setTextColor(SECONDARY);
        subtitle.setGravity(Gravity.CENTER);
        card.addView(subtitle);
        ui.gap(card, 18);

        if (!errorBanner.isEmpty()) {
            card.addView(alertBox(errorBanner));
            ui.gap(card, 14);
        }

        TextView userLabel = ui.text(tr("Usuario", "Username"), 13, true);
        userLabel.setTextColor(SECONDARY);
        card.addView(userLabel);
        ui.gap(card, 6);
        EditText userField = styledField(tr("Ej: juan.perez", "e.g. john.doe"),
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        if (!savedUsernameDraft.isEmpty()) userField.setText(savedUsernameDraft);
        card.addView(userField, ui.size(-1, 48));
        ui.gap(card, 14);

        TextView passLabel = ui.text(tr("Contraseña", "Password"), 13, true);
        passLabel.setTextColor(SECONDARY);
        card.addView(passLabel);
        ui.gap(card, 6);

        LinearLayout passRow = ui.row();
        passRow.setBackground(fieldBg());
        EditText passField = new EditText(activity);
        passField.setHint(tr("Ingresa tu contraseña", "Enter your password"));
        passField.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        passField.setSingleLine(true);
        passField.setTextSize(16);
        passField.setTextColor(INK);
        passField.setHintTextColor(SECONDARY);
        passField.setBackgroundColor(Color.TRANSPARENT);
        passField.setPadding(ui.dp(14), 0, ui.dp(8), 0);
        passRow.addView(passField, new LinearLayout.LayoutParams(0, ui.dp(48), 1));
        View eye = ui.iconButton("eye", tr("Mostrar contraseña", "Show password"), () -> {
            boolean hidden = passField.getTransformationMethod() != null;
            passField.setTransformationMethod(hidden ? null : PasswordTransformationMethod.getInstance());
            passField.setSelection(passField.length());
        });
        passRow.addView(eye, ui.size(42, 42));
        card.addView(passRow, ui.size(-1, 48));

        final EditText totpField;
        if (show2faField) {
            ui.gap(card, 14);
            TextView tLabel = ui.text(tr("Código 2FA (Authenticator)", "2FA Code (Authenticator)"), 13, true);
            tLabel.setTextColor(BLUE);
            card.addView(tLabel);
            ui.gap(card, 6);
            totpField = styledField("6 dígitos (ej: 482910)", InputType.TYPE_CLASS_NUMBER);
            card.addView(totpField, ui.size(-1, 48));
        } else {
            totpField = null;
        }
        ui.gap(card, 20);

        TextView submit = ui.primary(loading ? tr("Ingresando…", "Signing in…")
                : tr("Iniciar sesión", "Sign in"), () -> {});
        submit.setEnabled(!loading);
        submit.setAlpha(loading ? 0.6f : 1f);
        submit.setOnClickListener(v -> {
            if (loading) return;
            String u = userField.getText().toString().trim();
            String p = passField.getText().toString();
            String t = totpField != null ? totpField.getText().toString().trim() : "";
            savedUsernameDraft = u;
            if (u.isEmpty() || p.isEmpty()) {
                errorBanner = tr("Ingresa tu usuario y contraseña.", "Enter your username and password.");
                renderLogin();
                return;
            }
            loading = true;
            errorBanner = "";
            submit.setEnabled(false);
            submit.setText(tr("Ingresando…", "Signing in…"));
            client.login(u, p, t, new AddressBookClient.Callback<AddressBookClient.User>() {
                @Override public void onSuccess(AddressBookClient.User result) {
                    loading = false;
                    show2faField = false;
                    errorBanner = "";
                    host.onAccountChanged();
                    renderAddressBook();
                    refresh();
                }
                @Override public void onError(String message, boolean unauthorized) {
                    loading = false;
                    if (client.lastLoginRequired2FA()) show2faField = true;
                    errorBanner = message;
                    renderLogin();
                }
            });
        });
        card.addView(submit, ui.size(-1, 48));
    }

    private void refresh() {
        if (!client.isLoggedIn()) {
            renderLogin();
            return;
        }
        loading = true;
        renderAddressBook();
        client.fetchAll(new AddressBookClient.Callback<AddressBookClient.Snapshot>() {
            @Override public void onSuccess(AddressBookClient.Snapshot result) {
                loading = false;
                errorBanner = "";
                folders = result.folders;
                technicians = result.technicians;
                host.onAccountChanged();
                renderAddressBook();
            }
            @Override public void onError(String message, boolean unauthorized) {
                loading = false;
                errorBanner = message;
                if (unauthorized) {
                    folders = new ArrayList<>();
                    drilledFolderId = 0;
                    host.onAccountChanged();
                    renderLogin();
                } else {
                    renderAddressBook();
                }
            }
        });
    }

    private void renderAddressBook() {
        if (container == null) return;
        container.removeAllViews();

        // Filter chips bar (exact TeamViewer style: [ 📁 Grupos ] [ ★ Favoritos ] [ ● En línea ])
        HorizontalScrollView chipScroll = new HorizontalScrollView(activity);
        chipScroll.setHorizontalScrollBarEnabled(false);
        LinearLayout chipRow = ui.row();
        chipRow.setPadding(ui.dp(16), ui.dp(8), ui.dp(16), ui.dp(10));

        chipRow.addView(tvFilterPill("folder", tr("Grupos", "Groups"),
                viewMode == MODE_GROUPS && drilledFolderId == 0, () -> {
                    viewMode = MODE_GROUPS;
                    drilledFolderId = 0;
                    renderAddressBook();
                }));
        chipRow.addView(new View(activity), ui.size(8, 1));
        chipRow.addView(tvFilterPill("star", tr("Favoritos", "Favorites"),
                viewMode == MODE_FAVORITES, () -> {
                    viewMode = MODE_FAVORITES;
                    drilledFolderId = 0;
                    renderAddressBook();
                }));
        chipRow.addView(new View(activity), ui.size(8, 1));
        chipRow.addView(tvFilterPill("display", tr("En línea", "Online"),
                viewMode == MODE_ONLINE, () -> {
                    viewMode = MODE_ONLINE;
                    drilledFolderId = 0;
                    renderAddressBook();
                }));
        chipRow.addView(new View(activity), ui.size(8, 1));
        if (loading) {
            ProgressBar pb = new ProgressBar(activity);
            pb.setIndeterminate(true);
            chipRow.addView(pb, ui.size(20, 20));
        }
        chipScroll.addView(chipRow);
        container.addView(chipScroll);

        if (searchVisible) {
            LinearLayout searchBox = ui.column();
            searchBox.setPadding(ui.dp(16), 0, ui.dp(16), ui.dp(10));
            EditText search = styledField(
                    tr("Buscar equipo, ID o empresa…", "Search device, ID or company…"),
                    InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
            search.setText(searchQuery);
            search.setSelection(searchQuery.length());
            search.addTextChangedListener(new TextWatcher() {
                @Override public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
                @Override public void onTextChanged(CharSequence s, int start, int before, int count) {}
                @Override public void afterTextChanged(Editable s) {
                    String next = s.toString();
                    if (!next.equals(searchQuery)) {
                        searchQuery = next;
                        renderAddressBook();
                    }
                }
            });
            searchBox.addView(search, ui.size(-1, 44));
            container.addView(searchBox);
        }

        if (!errorBanner.isEmpty()) {
            LinearLayout errWrap = ui.column();
            errWrap.setPadding(ui.dp(16), 0, ui.dp(16), ui.dp(10));
            errWrap.addView(alertBox(errorBanner));
            container.addView(errWrap);
        }

        // Subheader / breadcrumb row ("Nombre ↑" or "‹ Grupos · Empresa")
        LinearLayout subHeader = ui.row();
        subHeader.setPadding(ui.dp(16), ui.dp(6), ui.dp(16), ui.dp(8));
        if (drilledFolderId > 0 || viewMode == MODE_ALL) {
            LinearLayout backChip = ui.row();
            backChip.setClickable(true);
            backChip.setFocusable(true);
            backChip.setOnClickListener(v -> {
                drilledFolderId = 0;
                viewMode = MODE_GROUPS;
                renderAddressBook();
            });
            backChip.addView(ui.icon("back", BLUE), ui.size(16, 16));
            backChip.addView(new View(activity), ui.size(4, 1));
            AddressBookClient.Folder current = findFolder(drilledFolderId);
            String label = viewMode == MODE_ALL
                    ? tr("Grupos  /  Todos los dispositivos", "Groups  /  All devices")
                    : tr("Grupos  /  ", "Groups  /  ") + (current != null ? current.name : "");
            TextView backTxt = ui.text(label, 13, true);
            backTxt.setTextColor(BLUE);
            backChip.addView(backTxt);
            subHeader.addView(backChip, new LinearLayout.LayoutParams(0, -2, 1));
        } else {
            TextView sortLbl = ui.text(tr("Nombre  ↑", "Name  ↑"), 13, false);
            sortLbl.setTextColor(SECONDARY);
            subHeader.addView(sortLbl, new LinearLayout.LayoutParams(0, -2, 1));
            int totalOnline = 0, totalDevs = 0;
            for (AddressBookClient.Folder f : folders) {
                totalDevs += f.devices.size();
                totalOnline += f.onlineCount();
            }
            TextView statLbl = ui.text(totalOnline + "/" + totalDevs + tr(" en línea", " online"), 12, true);
            statLbl.setTextColor(totalOnline > 0 ? GREEN : SECONDARY);
            subHeader.addView(statLbl);
        }
        container.addView(subHeader);

        String q = searchQuery.trim().toLowerCase(Locale.ROOT);
        boolean showingGroupsRoot = (viewMode == MODE_GROUPS && drilledFolderId == 0 && q.isEmpty());

        if (showingGroupsRoot) {
            renderGroupsRootList();
        } else {
            renderDevicesList(q);
        }
    }

    private void renderGroupsRootList() {
        // First row: "Todos los dispositivos gestionados" (exact match to TeamViewer screenshot #1)
        int allCount = 0;
        for (AddressBookClient.Folder f : folders) allCount += f.devices.size();
        LinearLayout allRow = ui.row();
        allRow.setPadding(ui.dp(16), ui.dp(14), ui.dp(16), ui.dp(14));
        allRow.setBackgroundColor(Color.WHITE);
        allRow.addView(ui.icon("devices", INK), ui.size(24, 24));
        allRow.addView(new View(activity), ui.size(16, 1));
        TextView allLbl = ui.text(tr("Todos los dispositivos gestionados", "All managed devices"), 16, false);
        allLbl.setTextColor(INK);
        allRow.addView(allLbl, new LinearLayout.LayoutParams(0, -2, 1));
        TextView allCnt = ui.text(String.valueOf(allCount), 13, true);
        allCnt.setTextColor(SECONDARY);
        allRow.addView(allCnt);
        allRow.setClickable(true);
        allRow.setFocusable(true);
        allRow.setOnClickListener(v -> {
            viewMode = MODE_ALL;
            drilledFolderId = 0;
            renderAddressBook();
        });
        container.addView(allRow);
        ui.divider(container);

        // Order folders as a recursive subfolder tree
        java.util.Map<Long, List<AddressBookClient.Folder>> byParent = new java.util.HashMap<>();
        java.util.Set<Long> allIds = new java.util.HashSet<>();
        for (AddressBookClient.Folder f : folders) allIds.add(f.id);
        for (AddressBookClient.Folder f : folders) {
            long pid = (f.parentId > 0 && allIds.contains(f.parentId)) ? f.parentId : 0L;
            byParent.computeIfAbsent(pid, k -> new ArrayList<>()).add(f);
        }
        for (List<AddressBookClient.Folder> ch : byParent.values()) {
            Collections.sort(ch, (a, b) -> a.name.compareToIgnoreCase(b.name));
        }
        List<AddressBookClient.Folder> ordered = new ArrayList<>();
        List<Integer> depths = new ArrayList<>();
        java.util.Set<Long> visited = new java.util.HashSet<>();
        java.util.ArrayDeque<long[]> stack = new java.util.ArrayDeque<>();
        List<AddressBookClient.Folder> roots = byParent.getOrDefault(0L, Collections.emptyList());
        for (int i = roots.size() - 1; i >= 0; i--) stack.push(new long[]{roots.get(i).id, 0});
        java.util.Map<Long, AddressBookClient.Folder> fById = new java.util.HashMap<>();
        for (AddressBookClient.Folder f : folders) fById.put(f.id, f);
        while (!stack.isEmpty()) {
            long[] cur = stack.pop();
            if (!visited.add(cur[0])) continue;
            AddressBookClient.Folder f = fById.get(cur[0]);
            if (f == null) continue;
            ordered.add(f);
            depths.add((int) cur[1]);
            List<AddressBookClient.Folder> ch = byParent.getOrDefault(f.id, Collections.emptyList());
            for (int i = ch.size() - 1; i >= 0; i--) stack.push(new long[]{ch.get(i).id, cur[1] + 1});
        }

        if (ordered.isEmpty() && !loading) {
            TextView empty = ui.text(tr("Aún no tienes grupos ni equipos. Pulsa + para crear uno.",
                    "No groups or devices yet. Tap + to create one."), 14, false);
            empty.setTextColor(SECONDARY);
            empty.setGravity(Gravity.CENTER);
            empty.setPadding(ui.dp(24), ui.dp(40), ui.dp(24), ui.dp(40));
            container.addView(empty);
            return;
        }

        for (int idx = 0; idx < ordered.size(); idx++) {
            AddressBookClient.Folder f = ordered.get(idx);
            int depth = Math.min(depths.get(idx), 4);
            LinearLayout row = ui.row();
            row.setPadding(ui.dp(16 + depth * 18), ui.dp(14), ui.dp(10), ui.dp(14));
            row.setBackgroundColor(Color.WHITE);

            int folderTint = "Soporte Rápido".equalsIgnoreCase(f.name) ? BLUE : TORO_AMBER;
            row.addView(ui.icon("folder", folderTint), ui.size(24, 24));
            row.addView(new View(activity), ui.size(14, 1));

            LinearLayout nameCol = ui.column();
            TextView nameTxt = ui.text((depth > 0 ? "↳ " : "") + f.name, 16, false);
            nameTxt.setTextColor(INK);
            nameTxt.setSingleLine(true);
            nameTxt.setEllipsize(TextUtils.TruncateAt.END);
            nameCol.addView(nameTxt);
            int on = f.onlineCount();
            TextView subTxt = ui.text(f.devices.size() + tr(" equipos", " devices")
                    + (on > 0 ? " · " + on + tr(" en línea", " online") : ""), 11, false);
            subTxt.setTextColor(on > 0 ? GREEN : SECONDARY);
            nameCol.addView(subTxt);
            row.addView(nameCol, new LinearLayout.LayoutParams(0, -2, 1));

            if (f.owned) {
                FrameLayout dots = new FrameLayout(activity);
                dots.addView(ui.icon("dots", SECONDARY), new FrameLayout.LayoutParams(ui.dp(20), ui.dp(20), Gravity.CENTER));
                dots.setClickable(true);
                dots.setFocusable(true);
                dots.setOnClickListener(v -> showFolderMenu(f));
                row.addView(dots, ui.size(38, 38));
            }

            row.setClickable(true);
            row.setFocusable(true);
            row.setOnClickListener(v -> {
                drilledFolderId = f.id;
                renderAddressBook();
            });
            container.addView(row);
            ui.divider(container);
        }
        ui.gap(container, 76);
    }

    private void renderDevicesList(String q) {
        List<AddressBookClient.Device> visible = new ArrayList<>();
        for (AddressBookClient.Folder f : folders) {
            if (drilledFolderId > 0 && f.id != drilledFolderId) continue;
            for (AddressBookClient.Device d : f.devices) {
                if (viewMode == MODE_FAVORITES && !d.isFavorite) continue;
                if (viewMode == MODE_ONLINE && !d.online) continue;
                if (!q.isEmpty()) {
                    String hay = (d.name + " " + d.deviceId + " " + d.folderName + " " + d.notes).toLowerCase(Locale.ROOT);
                    if (!hay.contains(q)) continue;
                }
                visible.add(d);
            }
        }
        Collections.sort(visible, (a, b) -> {
            if (a.isFavorite != b.isFavorite) return a.isFavorite ? -1 : 1;
            if (a.online != b.online) return a.online ? -1 : 1;
            return a.name.compareToIgnoreCase(b.name);
        });

        if (visible.isEmpty()) {
            TextView empty = ui.text(
                    q.isEmpty() ? tr("No hay equipos en esta vista.", "No devices in this view.")
                            : tr("No se encontraron coincidencias.", "No matching devices found."),
                    14, false);
            empty.setTextColor(SECONDARY);
            empty.setGravity(Gravity.CENTER);
            empty.setPadding(ui.dp(24), ui.dp(40), ui.dp(24), ui.dp(40));
            container.addView(empty);
            return;
        }

        for (AddressBookClient.Device d : visible) {
            container.addView(buildDeviceRow(d));
            ui.divider(container);
        }
        ui.gap(container, 76);
    }

    private View buildDeviceRow(AddressBookClient.Device d) {
        LinearLayout row = ui.row();
        row.setPadding(ui.dp(14), ui.dp(12), ui.dp(10), ui.dp(12));
        row.setBackgroundColor(Color.WHITE);

        // Monitor icon circle with online badge (TeamViewer mobile style)
        FrameLayout avatar = new FrameLayout(activity);
        avatar.setBackground(ui.background(d.online ? 0xFFE6F6EC : 0xFFF1F5F9, 20));
        avatar.addView(ui.icon("display", d.online ? GREEN : SECONDARY),
                new FrameLayout.LayoutParams(ui.dp(20), ui.dp(20), Gravity.CENTER));
        if (d.online) {
            View dot = new View(activity);
            GradientDrawable dg = ui.background(GREEN, 5);
            dg.setStroke(ui.dp(1.5f), Color.WHITE);
            dot.setBackground(dg);
            FrameLayout.LayoutParams dpDot = new FrameLayout.LayoutParams(ui.dp(10), ui.dp(10), Gravity.BOTTOM | Gravity.END);
            avatar.addView(dot, dpDot);
        }
        row.addView(avatar, ui.size(40, 40));
        row.addView(new View(activity), ui.size(12, 1));

        LinearLayout info = ui.column();
        TextView name = ui.text(d.name, 15, true);
        name.setTextColor(INK);
        name.setSingleLine(true);
        name.setEllipsize(TextUtils.TruncateAt.END);
        info.addView(name);
        ui.gap(info, 2);

        StringBuilder meta = new StringBuilder(MainActivity.formatId(d.deviceId));
        if (drilledFolderId == 0 && !d.folderName.isEmpty()) meta.append(" · ").append(d.folderName);
        TextView sub = ui.text(meta.toString(), 11, false);
        sub.setTextColor(SECONDARY);
        sub.setSingleLine(true);
        sub.setEllipsize(TextUtils.TruncateAt.END);
        info.addView(sub);
        if (!d.osName.isEmpty() || d.cpuPercent >= 0 || d.ramPercent >= 0 || d.diskPercent >= 0) {
            StringBuilder resLine = new StringBuilder();
            if (!d.osName.isEmpty()) resLine.append(d.osName);
            if (!d.appVersion.isEmpty()) {
                if (resLine.length() > 0) resLine.append(" · ");
                resLine.append("v").append(d.appVersion);
            }
            if (d.cpuPercent >= 0) {
                if (resLine.length() > 0) resLine.append(" · ");
                resLine.append("CPU ").append(d.cpuPercent).append("%");
            }
            if (d.ramPercent >= 0) {
                if (resLine.length() > 0) resLine.append(" · ");
                resLine.append("RAM ").append(d.ramPercent).append("%");
            }
            if (d.diskPercent >= 0) {
                if (resLine.length() > 0) resLine.append(" · ");
                resLine.append("Disco ").append(d.diskPercent).append("%");
            }
            TextView resTv = ui.text(resLine.toString(), 10, true);
            resTv.setTextColor(BLUE);
            resTv.setSingleLine(true);
            resTv.setEllipsize(TextUtils.TruncateAt.END);
            info.addView(resTv);
        }
        row.addView(info, new LinearLayout.LayoutParams(0, -2, 1));

        // Favorite star
        FrameLayout starBtn = new FrameLayout(activity);
        starBtn.addView(ui.icon(d.isFavorite ? "star_filled" : "star", d.isFavorite ? TORO_AMBER : 0xFFCBD5E1),
                new FrameLayout.LayoutParams(ui.dp(18), ui.dp(18), Gravity.CENTER));
        starBtn.setClickable(true);
        starBtn.setFocusable(true);
        starBtn.setOnClickListener(v -> {
            boolean next = !d.isFavorite;
            d.isFavorite = next;
            renderAddressBook();
            client.setDeviceFavorite(d.id, d.deviceId, next, new AddressBookClient.Callback<Boolean>() {
                @Override public void onSuccess(Boolean ok) { host.onAccountChanged(); }
                @Override public void onError(String m, boolean unauth) {}
            });
        });
        row.addView(starBtn, ui.size(34, 38));

        // Quick Connect swap arrows icon (TeamViewer blue)
        FrameLayout connBtn = new FrameLayout(activity);
        connBtn.addView(ui.icon("swap", BLUE), new FrameLayout.LayoutParams(ui.dp(20), ui.dp(20), Gravity.CENTER));
        connBtn.setClickable(true);
        connBtn.setFocusable(true);
        connBtn.setOnClickListener(v -> host.onConnectDevice(d.deviceId, d.password));
        row.addView(connBtn, ui.size(38, 38));

        // 3-dots menu
        FrameLayout moreBtn = new FrameLayout(activity);
        moreBtn.addView(ui.icon("dots", SECONDARY), new FrameLayout.LayoutParams(ui.dp(18), ui.dp(18), Gravity.CENTER));
        moreBtn.setClickable(true);
        moreBtn.setFocusable(true);
        moreBtn.setOnClickListener(v -> showDeviceMenu(d));
        row.addView(moreBtn, ui.size(34, 38));

        row.setClickable(true);
        row.setFocusable(true);
        row.setOnClickListener(v -> host.onConnectDevice(d.deviceId, d.password));
        return row;
    }

    private void showFolderMenu(AddressBookClient.Folder folder) {
        String[] items = {
                tr("+ Crear subcarpeta aquí", "+ Create subfolder here"),
                tr("Renombrar carpeta", "Rename folder"),
                tr("Compartir con técnico", "Share with technician"),
                tr("Eliminar carpeta", "Delete folder")
        };
        new AlertDialog.Builder(activity)
                .setTitle(folder.name)
                .setItems(items, (d, which) -> {
                    if (which == 0) showFolderDialog(null, folder.id, folder.name);
                    else if (which == 1) showFolderDialog(folder, folder.parentId, "");
                    else if (which == 2) showShareDialog(folder);
                    else confirmDeleteFolder(folder);
                })
                .show();
    }

    private void showDeviceMenu(AddressBookClient.Device device) {
        List<String> items = new ArrayList<>();
        List<String> keys = new ArrayList<>();
        items.add(tr("🖥 Conectar ahora", "🖥 Connect now")); keys.add("connect");
        items.add(tr("🩺 Diagnóstico, consola y scripts", "🩺 Diagnostics, console & scripts")); keys.add("diag");
        if (device.online) {
            items.add(tr("📁 Explorador de archivos", "📁 Background file explorer")); keys.add("files");
        } else if (!device.macAddress.isEmpty()) {
            items.add(tr("⚡ Encender equipo (Wake-on-LAN)", "⚡ Wake-on-LAN")); keys.add("wol");
        }
        items.add(tr("📹 Videollamada HD WebRTC", "📹 HD WebRTC Call")); keys.add("call");
        items.add(tr("💬 Abrir chat", "💬 Open chat")); keys.add("chat");
        items.add(device.isFavorite ? tr("☆ Quitar de favoritos", "☆ Remove favorite")
                : tr("★ Agregar a favoritos", "★ Add to favorites")); keys.add("fav");
        if (device.canEdit) {
            items.add(tr("✏ Editar equipo", "✏ Edit device")); keys.add("edit");
            items.add(tr("🗑 Eliminar equipo", "🗑 Delete device")); keys.add("delete");
        }
        new AlertDialog.Builder(activity)
                .setTitle(device.name)
                .setItems(items.toArray(new String[0]), (d, which) -> {
                    String k = keys.get(which);
                    switch (k) {
                        case "connect": host.onConnectDevice(device.deviceId, device.password); break;
                        case "diag": showDiagnosticsDialog(device); break;
                        case "files": showFileExplorerDialog(device, ""); break;
                        case "wol":
                            toast(tr("Enviando paquete Wake-on-LAN…", "Sending Wake-on-LAN…"));
                            client.triggerWakeOnLan(device.deviceId, new AddressBookClient.Callback<String>() {
                                @Override public void onSuccess(String msg) { toast("✓ " + msg); }
                                @Override public void onError(String m, boolean u) { toast(m); }
                            });
                            break;
                        case "call":
                            String room = "tb_" + device.deviceId + "_" + (System.currentTimeMillis() % 1000000L);
                            String techName = client.getCurrentUser() != null ? client.getCurrentUser().displayName : "Técnico";
                            String url = "https://" + client.getHost() + "/call/?room=" + room + "&mode=video&name=" + android.net.Uri.encode(techName);
                            try {
                                activity.startActivity(new android.content.Intent(android.content.Intent.ACTION_VIEW, android.net.Uri.parse(url)));
                            } catch (Exception e) { toast("No se pudo abrir navegador"); }
                            break;
                        case "chat": host.onOpenChat(device); break;
                        case "fav":
                            device.isFavorite = !device.isFavorite;
                            renderAddressBook();
                            client.setDeviceFavorite(device.id, device.deviceId, device.isFavorite, boolCallback());
                            break;
                        case "edit": showDeviceDialog(device); break;
                        case "delete": confirmDeleteDevice(device); break;
                    }
                })
                .show();
    }

    private void showDiagnosticsDialog(AddressBookClient.Device device) {
        LinearLayout box = dialogBody();
        StringBuilder resInfo = new StringBuilder("ID: " + MainActivity.formatId(device.deviceId));
        if (!device.osName.isEmpty()) resInfo.append(" · ").append(device.osName);
        if (device.cpuPercent >= 0) resInfo.append(" · CPU ").append(device.cpuPercent).append("%");
        if (device.ramPercent >= 0) resInfo.append(" · RAM ").append(device.ramPercent).append("%");
        if (device.diskPercent >= 0) resInfo.append(" · Disco ").append(device.diskPercent).append("%");
        if (!device.ipLocal.isEmpty()) resInfo.append("\nIP: ").append(device.ipLocal);
        if (!device.macAddress.isEmpty()) resInfo.append(" · MAC: ").append(device.macAddress);
        TextView metaTv = ui.text(resInfo.toString(), 12, true);
        metaTv.setTextColor(BLUE);
        box.addView(metaTv);
        ui.gap(box, 10);

        EditText cmdInput = styledField("Comando PowerShell / Bash...", InputType.TYPE_CLASS_TEXT);
        box.addView(cmdInput, ui.size(-1, 44));
        ui.gap(box, 8);

        TextView outTv = ui.text("Elige una acción rápida, script o escribe un comando.", 11, false);
        outTv.setTypeface(Typeface.MONOSPACE);
        outTv.setTextColor(0xFFE2E8F0);
        outTv.setBackgroundColor(0xFF0F172A);
        outTv.setPadding(ui.dp(10), ui.dp(10), ui.dp(10), ui.dp(10));
        outTv.setTextIsSelectable(true);
        ScrollView outScroll = new ScrollView(activity);
        outScroll.addView(outTv);

        java.util.function.BiConsumer<String, String> exec = (ctype, carg) -> {
            outTv.setText("Ejecutando " + ctype + " en segundo plano…");
            client.runRemoteCommandAndWait(device.deviceId, ctype, carg, new AddressBookClient.Callback<AddressBookClient.CommandResult>() {
                @Override public void onSuccess(AddressBookClient.CommandResult r) {
                    outTv.setText(r.output.isEmpty() ? (r.ok ? "✓ Completado sin salida." : "Error al ejecutar.") : r.output);
                }
                @Override public void onError(String m, boolean u) { outTv.setText("Error: " + m); }
            });
        };

        HorizontalScrollView qScroll = new HorizontalScrollView(activity);
        LinearLayout qRow = ui.row();
        String[][] quick = {{"Info", "diag_sysinfo", ""}, {"Red", "diag_net", ""}, {"Procesos", "diag_processes", ""}, {"Ping", "diag_ping", "8.8.8.8"}};
        for (String[] q : quick) {
            TextView b = ui.action(q[0], BLUE, () -> exec.accept(q[1], q[2]));
            b.setPadding(ui.dp(10), ui.dp(6), ui.dp(10), ui.dp(6));
            qRow.addView(b);
        }
        qScroll.addView(qRow);
        box.addView(qScroll);
        ui.gap(box, 6);

        LinearLayout scriptsWrap = ui.column();
        box.addView(scriptsWrap);
        client.fetchScripts(new AddressBookClient.Callback<List<AddressBookClient.SavedScript>>() {
            @Override public void onSuccess(List<AddressBookClient.SavedScript> scripts) {
                scriptsWrap.removeAllViews();
                if (scripts.isEmpty()) return;
                HorizontalScrollView scScroll = new HorizontalScrollView(activity);
                LinearLayout scRow = ui.row();
                for (AddressBookClient.SavedScript sc : scripts) {
                    TextView b = ui.action("▶ " + sc.name, TORO_NAVY, () -> exec.accept(sc.commandType, sc.commandText));
                    b.setPadding(ui.dp(8), ui.dp(6), ui.dp(8), ui.dp(6));
                    scRow.addView(b);
                }
                scScroll.addView(scRow);
                scriptsWrap.addView(scScroll);
            }
            @Override public void onError(String m, boolean u) {}
        });

        ui.gap(box, 8);
        box.addView(outScroll, ui.size(-1, 210));

        AlertDialog dlg = new AlertDialog.Builder(activity)
                .setTitle("🩺 " + device.name)
                .setView(box)
                .setNegativeButton(tr("Cerrar", "Close"), null)
                .setPositiveButton(tr("Ejecutar comando", "Run command"), null)
                .create();
        dlg.setOnShowListener(di -> dlg.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
            String txt = cmdInput.getText().toString().trim();
            if (!txt.isEmpty()) exec.accept("powershell", txt);
        }));
        dlg.show();
    }

    private void showFileExplorerDialog(AddressBookClient.Device device, String startPath) {
        LinearLayout box = dialogBody();
        TextView pathTv = ui.text(startPath.isEmpty() ? "Cargando carpeta remota…" : startPath, 12, true);
        pathTv.setTextColor(BLUE);
        box.addView(pathTv);
        ui.gap(box, 6);

        LinearLayout navRow = ui.row();
        LinearLayout listWrap = ui.column();
        ScrollView scroll = new ScrollView(activity);
        scroll.addView(listWrap);

        final String[] curPath = {startPath};
        final String[] parPath = {""};
        final org.json.JSONObject[] shortcuts = {new org.json.JSONObject()};

        final Runnable[] loader = new Runnable[1];
        loader[0] = () -> {
            pathTv.setText("Cargando " + (curPath[0].isEmpty() ? "Inicio" : curPath[0]) + "…");
            client.runRemoteCommandAndWait(device.deviceId, "fs_list", curPath[0], new AddressBookClient.Callback<AddressBookClient.CommandResult>() {
                @Override public void onSuccess(AddressBookClient.CommandResult r) {
                    if (!r.ok) { pathTv.setText("Error: " + r.output); return; }
                    try {
                        org.json.JSONObject j = new org.json.JSONObject(r.output);
                        curPath[0] = j.optString("path", "");
                        parPath[0] = j.optString("parent", "");
                        if (j.optJSONObject("shortcuts") != null) shortcuts[0] = j.optJSONObject("shortcuts");
                        pathTv.setText(curPath[0]);
                        listWrap.removeAllViews();
                        org.json.JSONArray entries = j.optJSONArray("entries");
                        if (entries == null || entries.length() == 0) {
                            listWrap.addView(ui.text("(Carpeta vacía)", 13, false));
                            return;
                        }
                        for (int i = 0; i < entries.length(); i++) {
                            org.json.JSONObject e = entries.optJSONObject(i);
                            if (e == null) continue;
                            boolean isDir = e.optBoolean("is_dir", false);
                            String eName = e.optString("name", "");
                            String eFull = e.optString("full_path", "");
                            long eSize = e.optLong("size", 0);
                            LinearLayout erow = ui.row();
                            erow.setPadding(ui.dp(6), ui.dp(10), ui.dp(6), ui.dp(10));
                            TextView tv = ui.text((isDir ? "📁 " : "📄 ") + eName + (isDir ? "" : " (" + (eSize / 1024) + " KB)"), 13, isDir);
                            tv.setTextColor(INK);
                            erow.addView(tv, new LinearLayout.LayoutParams(0, -2, 1));
                            erow.setClickable(true);
                            erow.setOnClickListener(v -> {
                                if (isDir) {
                                    curPath[0] = eFull;
                                    loader[0].run();
                                } else {
                                    String[] acts = {"⬇ Descargar a Descargas", "🗑 Eliminar"};
                                    new AlertDialog.Builder(activity).setTitle(eName).setItems(acts, (d2, w2) -> {
                                        if (w2 == 0) {
                                            toast("Descargando " + eName + "…");
                                            client.runRemoteCommandAndWait(device.deviceId, "fs_download", eFull, new AddressBookClient.Callback<AddressBookClient.CommandResult>() {
                                                @Override public void onSuccess(AddressBookClient.CommandResult dr) {
                                                    if (!dr.ok) { toast(dr.output); return; }
                                                    try {
                                                        byte[] bytes = android.util.Base64.decode(dr.output.trim(), android.util.Base64.DEFAULT);
                                                        java.io.File outDir = android.os.Environment.getExternalStoragePublicDirectory(android.os.Environment.DIRECTORY_DOWNLOADS);
                                                        if (outDir == null || !outDir.exists()) outDir = activity.getExternalFilesDir(android.os.Environment.DIRECTORY_DOWNLOADS);
                                                        java.io.File outFile = new java.io.File(outDir, eName);
                                                        try (java.io.FileOutputStream fos = new java.io.FileOutputStream(outFile)) { fos.write(bytes); }
                                                        toast("✓ Guardado en: " + outFile.getAbsolutePath());
                                                    } catch (Exception ex) { toast("Error guardando: " + ex.getMessage()); }
                                                }
                                                @Override public void onError(String m, boolean u) { toast(m); }
                                            });
                                        } else {
                                            client.runRemoteCommandAndWait(device.deviceId, "fs_delete", eFull, new AddressBookClient.Callback<AddressBookClient.CommandResult>() {
                                                @Override public void onSuccess(AddressBookClient.CommandResult dr) { toast(dr.output); loader[0].run(); }
                                                @Override public void onError(String m, boolean u) { toast(m); }
                                            });
                                        }
                                    }).show();
                                }
                            });
                            listWrap.addView(erow);
                            ui.divider(listWrap);
                        }
                    } catch (Exception ex) { pathTv.setText("Error leyendo listado."); }
                }
                @Override public void onError(String m, boolean u) { pathTv.setText("Error: " + m); }
            });
        };

        navRow.addView(ui.action("🏠", BLUE, () -> { curPath[0] = shortcuts[0].optString("home", ""); loader[0].run(); }));
        navRow.addView(ui.action("⬆", BLUE, () -> { curPath[0] = parPath[0]; loader[0].run(); }));
        navRow.addView(ui.action("Escritorio", BLUE, () -> { curPath[0] = shortcuts[0].optString("desktop", ""); loader[0].run(); }));
        navRow.addView(ui.action("Descargas", BLUE, () -> { curPath[0] = shortcuts[0].optString("downloads", ""); loader[0].run(); }));
        box.addView(navRow);
        ui.gap(box, 6);
        box.addView(scroll, ui.size(-1, 300));

        new AlertDialog.Builder(activity)
                .setTitle("📁 " + device.name)
                .setView(box)
                .setNegativeButton(tr("Cerrar", "Close"), null)
                .show();
        loader[0].run();
    }

    private View tvFilterPill(String iconName, String label, boolean active, Runnable click) {
        LinearLayout pill = ui.row();
        pill.setPadding(ui.dp(12), ui.dp(8), ui.dp(14), ui.dp(8));
        GradientDrawable bg = ui.background(active ? TORO_SOFT_BLUE : Color.WHITE, 10);
        bg.setStroke(ui.dp(1), active ? 0xFFBAE6FD : LINE);
        pill.setBackground(bg);
        pill.addView(ui.icon(iconName, active ? TORO_NAVY : SECONDARY), ui.size(16, 16));
        pill.addView(new View(activity), ui.size(6, 1));
        TextView tv = ui.text(label, 13, active);
        tv.setTextColor(active ? TORO_NAVY : INK);
        pill.addView(tv);
        pill.setClickable(true);
        pill.setFocusable(true);
        pill.setOnClickListener(v -> click.run());
        return pill;
    }

    private void showFolderDialog(AddressBookClient.Folder existing) {
        showFolderDialog(existing, 0L, "");
    }

    private void showFolderDialog(AddressBookClient.Folder existing, long parentId, String parentName) {
        LinearLayout box = dialogBody();
        EditText input = styledField(parentId > 0 ? tr("Nombre de la subcarpeta", "Subfolder name")
                        : tr("Nombre de la empresa", "Company name"),
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        if (existing != null) input.setText(existing.name);
        box.addView(input, ui.size(-1, 46));

        String title = existing != null ? tr("Renombrar carpeta", "Rename folder")
                : (parentId > 0 ? tr("Nueva subcarpeta en «" + parentName + "»", "New subfolder in «" + parentName + "»")
                : tr("Nueva empresa", "New company"));
        new AlertDialog.Builder(activity)
                .setTitle(title)
                .setView(box)
                .setNegativeButton(tr("Cancelar", "Cancel"), null)
                .setPositiveButton(tr("Guardar", "Save"), (d, w) -> {
                    String name = input.getText().toString().trim();
                    if (name.isEmpty()) return;
                    if (existing == null) {
                        client.createFolder(name, parentId, new AddressBookClient.Callback<Long>() {
                            @Override public void onSuccess(Long id) { refresh(); }
                            @Override public void onError(String m, boolean unauth) { handleOpError(m, unauth); }
                        });
                    } else {
                        client.renameFolder(existing.id, name, boolCallback());
                    }
                })
                .show();
    }

    private void confirmDeleteFolder(AddressBookClient.Folder folder) {
        new AlertDialog.Builder(activity)
                .setTitle(tr("Eliminar empresa", "Delete company"))
                .setMessage(tr("¿Eliminar «" + folder.name + "» junto con todos sus equipos?",
                               "Delete «" + folder.name + "» and all its devices?"))
                .setNegativeButton(tr("Cancelar", "Cancel"), null)
                .setPositiveButton(tr("Eliminar", "Delete"), (d, w) ->
                        client.deleteFolder(folder.id, new AddressBookClient.Callback<Boolean>() {
                            @Override public void onSuccess(Boolean ok) {
                                drilledFolderId = 0;
                                refresh();
                            }
                            @Override public void onError(String m, boolean unauth) { handleOpError(m, unauth); }
                        }))
                .show();
    }

    private void showDeviceDialog(AddressBookClient.Device existing) {
        List<AddressBookClient.Folder> editable = editableFolders();
        if (editable.isEmpty()) {
            toast(tr("Primero crea una empresa.", "Create a company first."));
            return;
        }
        ScrollView scroll = new ScrollView(activity);
        LinearLayout box = dialogBody();
        scroll.addView(box);

        TextView fLabel = ui.text(tr("Empresa", "Company"), 12, true);
        fLabel.setTextColor(SECONDARY);
        box.addView(fLabel);
        ui.gap(box, 4);
        Spinner folderSpinner = new Spinner(activity);
        List<String> folderNames = new ArrayList<>();
        int initialIndex = 0;
        long preferredFolder = existing != null ? existing.folderId : drilledFolderId;
        for (int i = 0; i < editable.size(); i++) {
            AddressBookClient.Folder f = editable.get(i);
            folderNames.add(f.owned ? f.name : f.name + " (@" + f.ownerUsername + ")");
            if (f.id == preferredFolder) initialIndex = i;
        }
        folderSpinner.setAdapter(new ArrayAdapter<>(activity,
                android.R.layout.simple_spinner_dropdown_item, folderNames));
        folderSpinner.setSelection(initialIndex);
        box.addView(folderSpinner, ui.size(-1, 44));
        ui.gap(box, 10);

        EditText nameInput = styledField(tr("Nombre del equipo (ej: Servidor Oficina)", "Device name"),
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        if (existing != null) nameInput.setText(existing.name);
        box.addView(nameInput, ui.size(-1, 46));
        ui.gap(box, 10);

        EditText idInput = styledField(tr("ID de 9 dígitos", "9-digit ID"), InputType.TYPE_CLASS_NUMBER);
        if (existing != null) idInput.setText(existing.deviceId);
        box.addView(idInput, ui.size(-1, 46));
        ui.gap(box, 10);

        EditText pwInput = styledField(
                existing != null && existing.hasPassword
                        ? tr("Contraseña (vacío = mantener guardada)", "Password (blank = keep saved)")
                        : tr("Contraseña de acceso (opcional)", "Access password (optional)"),
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD);
        box.addView(pwInput, ui.size(-1, 46));
        ui.gap(box, 10);

        EditText notesInput = styledField(tr("Nota (opcional)", "Note (optional)"),
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        if (existing != null) notesInput.setText(existing.notes);
        box.addView(notesInput, ui.size(-1, 46));

        new AlertDialog.Builder(activity)
                .setTitle(existing == null ? tr("Agregar equipo", "Add device")
                        : tr("Editar equipo", "Edit device"))
                .setView(scroll)
                .setNegativeButton(tr("Cancelar", "Cancel"), null)
                .setPositiveButton(tr("Guardar", "Save"), (d, w) -> {
                    int pos = Math.max(0, folderSpinner.getSelectedItemPosition());
                    long fid = editable.get(pos).id;
                    String name = nameInput.getText().toString().trim();
                    String devId = idInput.getText().toString().replaceAll("[^0-9]", "");
                    String pw = pwInput.getText().toString();
                    String notes = notesInput.getText().toString().trim();
                    boolean keepPw = existing != null && existing.hasPassword && pw.isEmpty();
                    if (name.isEmpty() || devId.length() != 9) {
                        toast(tr("Ingresa nombre e ID de 9 dígitos.", "Enter a name and 9-digit ID."));
                        return;
                    }
                    client.saveDevice(existing == null ? 0 : existing.id, fid, name, devId,
                            pw, keepPw, notes, boolCallback());
                })
                .show();
    }

    private void confirmDeleteDevice(AddressBookClient.Device device) {
        new AlertDialog.Builder(activity)
                .setTitle(tr("Eliminar equipo", "Delete device"))
                .setMessage(tr("¿Eliminar el equipo «" + device.name + "»?",
                               "Delete device «" + device.name + "»?"))
                .setNegativeButton(tr("Cancelar", "Cancel"), null)
                .setPositiveButton(tr("Eliminar", "Delete"), (d, w) ->
                        client.deleteDevice(device.id, boolCallback()))
                .show();
    }

    private void showShareDialog(AddressBookClient.Folder folder) {
        ScrollView scroll = new ScrollView(activity);
        LinearLayout box = dialogBody();
        scroll.addView(box);

        EditText userInput = styledField(tr("Usuario del técnico", "Technician username"),
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        box.addView(userInput, ui.size(-1, 46));
        ui.gap(box, 8);

        if (!technicians.isEmpty()) {
            HorizontalScrollView techScroll = new HorizontalScrollView(activity);
            techScroll.setHorizontalScrollBarEnabled(false);
            LinearLayout techRow = ui.row();
            for (AddressBookClient.User t : technicians) {
                techRow.addView(pillButton("@" + t.username, TORO_SOFT_BLUE, BLUE,
                        () -> userInput.setText(t.username)));
                techRow.addView(new View(activity), ui.size(6, 1));
            }
            techScroll.addView(techRow);
            box.addView(techScroll);
            ui.gap(box, 10);
        }

        Spinner permSpinner = new Spinner(activity);
        permSpinner.setAdapter(new ArrayAdapter<>(activity,
                android.R.layout.simple_spinner_dropdown_item,
                new String[]{
                        tr("Solo ver y conectar", "View & connect only"),
                        tr("Puede ver, conectar y editar", "Can view, connect & edit")
                }));
        box.addView(permSpinner, ui.size(-1, 44));

        final AlertDialog[] shareDialogRef = new AlertDialog[1];
        if (!folder.shares.isEmpty()) {
            ui.gap(box, 14);
            TextView existingTitle = ui.text(tr("Compartida con:", "Shared with:"), 13, true);
            existingTitle.setTextColor(SECONDARY);
            box.addView(existingTitle);
            ui.gap(box, 6);
            for (AddressBookClient.Share sh : folder.shares) {
                LinearLayout row = ui.row();
                row.setPadding(0, ui.dp(6), 0, ui.dp(6));
                TextView info = ui.text(
                        sh.username + " · " + ("edit".equals(sh.permission)
                                ? tr("Editar", "Edit") : tr("Ver", "View")),
                        13, false);
                row.addView(info, new LinearLayout.LayoutParams(0, -2, 1));
                final long uid = sh.userId;
                row.addView(pillButton(tr("Quitar", "Remove"), 0xFFFFECEB, RED, () -> {
                    if (shareDialogRef[0] != null) shareDialogRef[0].dismiss();
                    client.removeShare(folder.id, uid, boolCallback());
                }));
                box.addView(row);
            }
        }

        shareDialogRef[0] = new AlertDialog.Builder(activity)
                .setTitle(tr("Compartir: ", "Share: ") + folder.name)
                .setView(scroll)
                .setNegativeButton(tr("Cerrar", "Close"), null)
                .setPositiveButton(tr("Compartir", "Share"), (d, w) -> {
                    String uname = userInput.getText().toString().trim();
                    if (uname.isEmpty()) return;
                    String perm = permSpinner.getSelectedItemPosition() == 1 ? "edit" : "view";
                    client.addShare(folder.id, uname, perm, boolCallback());
                })
                .show();
    }

    private AddressBookClient.Callback<Boolean> boolCallback() {
        return new AddressBookClient.Callback<Boolean>() {
            @Override public void onSuccess(Boolean ok) { refresh(); }
            @Override public void onError(String message, boolean unauthorized) {
                handleOpError(message, unauthorized);
            }
        };
    }

    private void handleOpError(String message, boolean unauthorized) {
        errorBanner = message;
        toast(message);
        if (unauthorized) {
            folders = new ArrayList<>();
            drilledFolderId = 0;
            renderLogin();
        } else {
            renderAddressBook();
        }
    }

    private AddressBookClient.Folder findFolder(long id) {
        for (AddressBookClient.Folder f : folders) if (f.id == id) return f;
        return null;
    }

    private List<AddressBookClient.Folder> editableFolders() {
        List<AddressBookClient.Folder> out = new ArrayList<>();
        for (AddressBookClient.Folder f : folders) if (f.canEdit()) out.add(f);
        return out;
    }

    private LinearLayout dialogBody() {
        LinearLayout box = ui.column();
        box.setPadding(ui.dp(20), ui.dp(14), ui.dp(20), ui.dp(6));
        return box;
    }

    private GradientDrawable fieldBg() {
        GradientDrawable bg = ui.background(BACKGROUND, 10);
        bg.setStroke(ui.dp(1), LINE);
        return bg;
    }

    private EditText styledField(String hint, int inputType) {
        EditText v = new EditText(activity);
        v.setHint(hint);
        v.setInputType(inputType);
        v.setSingleLine(true);
        v.setTextSize(15);
        v.setTextColor(INK);
        v.setHintTextColor(SECONDARY);
        v.setPadding(ui.dp(12), 0, ui.dp(12), 0);
        v.setBackground(fieldBg());
        v.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO);
        return v;
    }

    private TextView alertBox(String message) {
        TextView tv = ui.text(message, 13, false);
        tv.setTextColor(0xFFB42318);
        tv.setPadding(ui.dp(12), ui.dp(10), ui.dp(12), ui.dp(10));
        GradientDrawable bg = ui.background(0xFFFEF3F2, 10);
        bg.setStroke(ui.dp(1), 0xFFFECDCA);
        tv.setBackground(bg);
        return tv;
    }

    private TextView pillButton(String label, int bgColor, int fgColor, Runnable click) {
        TextView tv = ui.text(label, 13, true);
        tv.setTextColor(fgColor);
        tv.setGravity(Gravity.CENTER);
        tv.setPadding(ui.dp(12), ui.dp(8), ui.dp(12), ui.dp(8));
        GradientDrawable bg = ui.background(bgColor, 10);
        if (bgColor == Color.WHITE) bg.setStroke(ui.dp(1), LINE);
        tv.setBackground(bg);
        tv.setClickable(true);
        tv.setFocusable(true);
        tv.setOnClickListener(v -> click.run());
        return tv;
    }

    private void toast(String message) {
        Toast.makeText(activity, message, Toast.LENGTH_SHORT).show();
    }
}
