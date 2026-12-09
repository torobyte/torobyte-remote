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
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

import static cn.crossdesk.mobile.MobileUi.*;

/** Native Android synced Address Book screen (companies, shared folders, 1-tap connect). */
final class AddressBookPage {
    interface Host {
        void onConnectDevice(String deviceId, String savedPassword);
    }

    private final Activity activity;
    private final MobileUi ui;
    private final AddressBookClient client;
    private final Host host;

    private LinearLayout container;
    private List<AddressBookClient.Folder> folders = new ArrayList<>();
    private List<AddressBookClient.User> technicians = new ArrayList<>();
    private long selectedFolderId = 0;
    private String searchQuery = "";
    private boolean loading = false;
    private String errorBanner = "";

    AddressBookPage(Activity activity, MobileUi ui, AddressBookClient client, Host host) {
        this.activity = activity;
        this.ui = ui;
        this.client = client;
        this.host = host;
    }

    private static String tr(String es, String en) {
        return L10n.isEnglish() ? en : es;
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

    private void renderLogin() {
        if (container == null) return;
        container.removeAllViews();

        LinearLayout card = ui.column();
        card.setPadding(ui.dp(20), ui.dp(22), ui.dp(20), ui.dp(22));
        container.addView(ui.shadowCard(card, 18));

        TextView title = ui.text(tr("Cuenta de técnico", "Technician account"), 20, true);
        card.addView(title);
        ui.gap(card, 6);
        TextView subtitle = ui.text(
                tr("Inicia sesión para ver tus empresas y conectarte con un toque a tus equipos guardados.",
                   "Sign in to view your companies and connect to your saved devices in one tap."),
                13, false);
        subtitle.setTextColor(SECONDARY);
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
        EditText userField = styledField(tr("Ingresa tu usuario", "Enter your username"),
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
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
        ui.gap(card, 20);

        TextView submit = ui.primary(loading ? tr("Ingresando…", "Signing in…")
                : tr("Iniciar sesión", "Sign in"), () -> {});
        submit.setEnabled(!loading);
        submit.setAlpha(loading ? 0.6f : 1f);
        submit.setOnClickListener(v -> {
            if (loading) return;
            String u = userField.getText().toString().trim();
            String p = passField.getText().toString();
            if (u.isEmpty() || p.isEmpty()) {
                errorBanner = tr("Ingresa tu usuario y contraseña.", "Enter your username and password.");
                renderLogin();
                return;
            }
            loading = true;
            errorBanner = "";
            submit.setEnabled(false);
            submit.setText(tr("Ingresando…", "Signing in…"));
            client.login(u, p, new AddressBookClient.Callback<AddressBookClient.User>() {
                @Override public void onSuccess(AddressBookClient.User result) {
                    loading = false;
                    errorBanner = "";
                    renderAddressBook();
                    refresh();
                }
                @Override public void onError(String message, boolean unauthorized) {
                    loading = false;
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
                renderAddressBook();
            }
            @Override public void onError(String message, boolean unauthorized) {
                loading = false;
                errorBanner = message;
                if (unauthorized) {
                    folders = new ArrayList<>();
                    selectedFolderId = 0;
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

        // Account header bar
        LinearLayout accountCard = ui.column();
        accountCard.setPadding(ui.dp(14), ui.dp(12), ui.dp(14), ui.dp(12));
        ui.card(accountCard, 14);
        LinearLayout topRow = ui.row();
        AddressBookClient.User user = client.getCurrentUser();
        LinearLayout userInfo = ui.column();
        TextView userTitle = ui.text(user != null ? user.label() : tr("Técnico conectado", "Signed in"), 14, true);
        userTitle.setSingleLine(true);
        userTitle.setEllipsize(TextUtils.TruncateAt.END);
        userInfo.addView(userTitle);
        int totalDevs = 0, totalOnline = 0;
        for (AddressBookClient.Folder f : folders) {
            totalDevs += f.devices.size();
            totalOnline += f.onlineCount();
        }
        TextView userSub = ui.text(
                (user != null ? user.planLabel() + " · " : "") +
                tr(totalOnline + " en línea de " + totalDevs + " equipos",
                   totalOnline + " online of " + totalDevs + " devices"),
                12, false);
        userSub.setTextColor(totalOnline > 0 ? GREEN : SECONDARY);
        userInfo.addView(userSub);
        topRow.addView(userInfo, new LinearLayout.LayoutParams(0, -2, 1));

        if (loading) {
            ProgressBar pb = new ProgressBar(activity);
            pb.setIndeterminate(true);
            topRow.addView(pb, ui.size(24, 24));
        } else {
            View refreshBtn = ui.iconButton("refresh", tr("Actualizar", "Refresh"), this::refresh);
            topRow.addView(refreshBtn, ui.size(36, 36));
        }
        View sp = new View(activity);
        topRow.addView(sp, ui.size(8, 1));
        TextView logoutBtn = pillButton(tr("Salir", "Sign out"), 0xFFFFECEB, RED, () ->
                client.logout(() -> {
                    folders = new ArrayList<>();
                    technicians = new ArrayList<>();
                    selectedFolderId = 0;
                    errorBanner = "";
                    renderLogin();
                }));
        topRow.addView(logoutBtn);
        accountCard.addView(topRow);
        container.addView(accountCard);
        ui.gap(container, 12);

        if (!errorBanner.isEmpty()) {
            container.addView(alertBox(errorBanner));
            ui.gap(container, 12);
        }

        // Search input
        EditText search = styledField(
                tr("Buscar equipo, ID, empresa o nota…", "Search device, ID, company or note…"),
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
                    rebuildDeviceList();
                }
            }
        });
        container.addView(search, ui.size(-1, 44));
        ui.gap(container, 12);

        // Company filter chips
        AddressBookClient.Folder selectedFolder = selectedFolderId > 0 ? findFolder(selectedFolderId) : null;
        if (selectedFolderId > 0 && selectedFolder == null) selectedFolderId = 0;

        int favCount = 0;
        for (AddressBookClient.Folder f : folders) {
            for (AddressBookClient.Device d : f.devices) {
                if (d.isFavorite) favCount++;
            }
        }

        HorizontalScrollView chipScroll = new HorizontalScrollView(activity);
        chipScroll.setHorizontalScrollBarEnabled(false);
        LinearLayout chipRow = ui.row();
        chipRow.addView(folderChip(tr("Todos", "All") + " (" + totalOnline + "/" + totalDevs + ")",
                selectedFolderId == 0, false, () -> {
                    selectedFolderId = 0;
                    renderAddressBook();
                }));
        chipRow.addView(new View(activity), ui.size(8, 1));
        chipRow.addView(folderChip("★ " + tr("Favoritos", "Favorites") + " (" + favCount + ")",
                selectedFolderId == -1, false, () -> {
                    selectedFolderId = -1;
                    renderAddressBook();
                }));
        for (AddressBookClient.Folder f : folders) {
            View gap = new View(activity);
            chipRow.addView(gap, ui.size(8, 1));
            String label = f.name + " (" + f.onlineCount() + "/" + f.devices.size() + ")";
            if (!f.owned) label += " · @" + f.ownerUsername;
            final long fid = f.id;
            chipRow.addView(folderChip(label, selectedFolderId == fid, !f.owned, () -> {
                selectedFolderId = fid;
                renderAddressBook();
            }));
        }
        chipScroll.addView(chipRow);
        container.addView(chipScroll, ui.size(-1, -2));
        ui.gap(container, 12);

        // Action toolbar
        HorizontalScrollView actionScroll = new HorizontalScrollView(activity);
        actionScroll.setHorizontalScrollBarEnabled(false);
        LinearLayout actionRow = ui.row();
        actionRow.addView(pillButton("+ " + tr("Empresa", "Company"), 0xFFE8F1FD, BLUE,
                () -> showFolderDialog(null)));
        List<AddressBookClient.Folder> editable = editableFolders();
        if (!editable.isEmpty()) {
            actionRow.addView(new View(activity), ui.size(8, 1));
            actionRow.addView(pillButton("+ " + tr("Equipo", "Device"), BLUE, Color.WHITE,
                    () -> showDeviceDialog(null)));
        }
        if (selectedFolder != null && selectedFolder.owned) {
            final AddressBookClient.Folder target = selectedFolder;
            actionRow.addView(new View(activity), ui.size(8, 1));
            actionRow.addView(pillButton(tr("Compartir", "Share"), Color.WHITE, INK,
                    () -> showShareDialog(target)));
            actionRow.addView(new View(activity), ui.size(8, 1));
            actionRow.addView(pillButton(tr("Renombrar", "Rename"), Color.WHITE, INK,
                    () -> showFolderDialog(target)));
            actionRow.addView(new View(activity), ui.size(8, 1));
            actionRow.addView(pillButton(tr("Eliminar", "Delete"), 0xFFFFECEB, RED,
                    () -> confirmDeleteFolder(target)));
        }
        actionScroll.addView(actionRow);
        container.addView(actionScroll, ui.size(-1, -2));
        ui.gap(container, 14);

        deviceListContainer = ui.column();
        container.addView(deviceListContainer, ui.size(-1, -2));
        rebuildDeviceList();
    }

    private LinearLayout deviceListContainer;

    private void rebuildDeviceList() {
        if (deviceListContainer == null) return;
        deviceListContainer.removeAllViews();

        String q = searchQuery.trim().toLowerCase(Locale.ROOT);
        List<AddressBookClient.Device> visible = new ArrayList<>();
        for (AddressBookClient.Folder f : folders) {
            if (selectedFolderId > 0 && f.id != selectedFolderId) continue;
            for (AddressBookClient.Device d : f.devices) {
                if (selectedFolderId == -1 && !d.isFavorite) continue;
                if (!q.isEmpty()) {
                    String hay = (d.name + " " + d.deviceId + " " + f.name + " " + d.notes)
                            .toLowerCase(Locale.ROOT);
                    if (!hay.contains(q)) continue;
                }
                visible.add(d);
            }
        }

        if (visible.isEmpty()) {
            LinearLayout empty = ui.column();
            empty.setGravity(Gravity.CENTER);
            empty.setPadding(ui.dp(20), ui.dp(28), ui.dp(20), ui.dp(28));
            ui.card(empty, 16);
            TextView msg = ui.text(
                    folders.isEmpty()
                            ? tr("Crea tu primera empresa con «+ Empresa» para empezar a guardar equipos.",
                                 "Create your first company with «+ Company» to start saving devices.")
                            : tr("No hay equipos que coincidan con esta vista.",
                                 "No devices match this view."),
                    14, false);
            msg.setTextColor(SECONDARY);
            msg.setGravity(Gravity.CENTER);
            empty.addView(msg);
            deviceListContainer.addView(empty);
            return;
        }

        for (int i = 0; i < visible.size(); i++) {
            deviceListContainer.addView(buildDeviceCard(visible.get(i)));
            if (i + 1 < visible.size()) ui.gap(deviceListContainer, 10);
        }
    }

    private View buildDeviceCard(AddressBookClient.Device d) {
        LinearLayout card = ui.column();
        card.setPadding(ui.dp(14), ui.dp(14), ui.dp(14), ui.dp(14));
        ui.card(card, 14);

        LinearLayout header = ui.row();
        TextView starBtn = ui.text(d.isFavorite ? "★" : "☆", 18, true);
        starBtn.setTextColor(d.isFavorite ? 0xFFF59E0B : SECONDARY);
        starBtn.setPadding(0, 0, ui.dp(8), 0);
        starBtn.setOnClickListener(v -> {
            final boolean next = !d.isFavorite;
            d.isFavorite = next;
            renderAddressBook();
            client.setDeviceFavorite(d.id, d.deviceId, next, new AddressBookClient.Callback<Boolean>() {
                @Override public void onSuccess(Boolean res) {}
                @Override public void onError(String message, boolean unauthorized) {}
            });
        });
        header.addView(starBtn);
        View dot = new View(activity);
        dot.setBackground(ui.background(d.online ? GREEN : 0xFFB0B3B8, 5));
        header.addView(dot, ui.size(10, 10));
        header.addView(new View(activity), ui.size(8, 1));

        TextView name = ui.text(d.name, 16, true);
        name.setSingleLine(true);
        name.setEllipsize(TextUtils.TruncateAt.END);
        header.addView(name, new LinearLayout.LayoutParams(0, -2, 1));

        if (selectedFolderId <= 0 && !d.folderName.isEmpty()) {
            TextView tag = badge(d.folderName, 0xFFEFF3F8, 0xFF3B4A5E);
            header.addView(tag);
        }
        card.addView(header);
        ui.gap(card, 6);

        LinearLayout meta = ui.row();
        TextView idText = ui.text("ID: " + MainActivity.formatId(d.deviceId), 13, false);
        idText.setTextColor(SECONDARY);
        meta.addView(idText);
        meta.addView(new View(activity), ui.size(10, 1));
        TextView status = ui.text(
                d.online ? tr("En línea", "Online") : tr("Desconectado", "Offline"),
                12, true);
        status.setTextColor(d.online ? GREEN : SECONDARY);
        meta.addView(status);
        if (d.hasPassword) {
            meta.addView(new View(activity), ui.size(8, 1));
            meta.addView(badge(tr("Clave guardada", "Password saved"), 0xFFE6F4EA, GREEN));
        }
        card.addView(meta);

        if (!d.notes.isEmpty()) {
            ui.gap(card, 6);
            TextView notes = ui.text(d.notes, 12, false);
            notes.setTextColor(SECONDARY);
            card.addView(notes);
        }

        ui.gap(card, 12);
        LinearLayout actions = ui.row();
        TextView connectBtn = ui.primary(tr("Conectar", "Connect"),
                () -> host.onConnectDevice(d.deviceId, d.password));
        connectBtn.setMinHeight(ui.dp(40));
        actions.addView(connectBtn, new LinearLayout.LayoutParams(0, ui.dp(40), 1));

        if (d.canEdit) {
            actions.addView(new View(activity), ui.size(8, 1));
            actions.addView(pillButton(tr("Editar", "Edit"), 0xFFF2F4F7, INK,
                    () -> showDeviceDialog(d)));
            actions.addView(new View(activity), ui.size(6, 1));
            actions.addView(pillButton(tr("Eliminar", "Delete"), 0xFFFFECEB, RED,
                    () -> confirmDeleteDevice(d)));
        }
        card.addView(actions);
        return card;
    }

    private void showFolderDialog(AddressBookClient.Folder existing) {
        LinearLayout box = dialogBody();
        EditText input = styledField(tr("Nombre de la empresa", "Company name"),
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        if (existing != null) input.setText(existing.name);
        box.addView(input, ui.size(-1, 46));

        new AlertDialog.Builder(activity)
                .setTitle(existing == null ? tr("Nueva empresa", "New company")
                        : tr("Renombrar empresa", "Rename company"))
                .setView(box)
                .setNegativeButton(tr("Cancelar", "Cancel"), null)
                .setPositiveButton(tr("Guardar", "Save"), (d, w) -> {
                    String name = input.getText().toString().trim();
                    if (name.isEmpty()) return;
                    if (existing == null) {
                        client.createFolder(name, new AddressBookClient.Callback<Long>() {
                            @Override public void onSuccess(Long id) {
                                if (id != null && id > 0) selectedFolderId = id;
                                refresh();
                            }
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
                .setPositiveButton(tr("Eliminar", "Delete"), (d, w) -> {
                    client.deleteFolder(folder.id, new AddressBookClient.Callback<Boolean>() {
                        @Override public void onSuccess(Boolean ok) {
                            selectedFolderId = 0;
                            refresh();
                        }
                        @Override public void onError(String m, boolean unauth) { handleOpError(m, unauth); }
                    });
                })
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
        long preferredFolder = existing != null ? existing.folderId : selectedFolderId;
        for (int i = 0; i < editable.size(); i++) {
            AddressBookClient.Folder f = editable.get(i);
            folderNames.add(f.owned ? f.name : f.name + " (@" + f.ownerUsername + ")");
            if (f.id == preferredFolder) initialIndex = i;
        }
        ArrayAdapter<String> adapter = new ArrayAdapter<>(activity,
                android.R.layout.simple_spinner_dropdown_item, folderNames);
        folderSpinner.setAdapter(adapter);
        folderSpinner.setSelection(initialIndex);
        box.addView(folderSpinner, ui.size(-1, 44));
        ui.gap(box, 10);

        EditText nameInput = styledField(tr("Nombre del equipo (ej: Servidor Oficina)", "Device name"),
                InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        if (existing != null) nameInput.setText(existing.name);
        box.addView(nameInput, ui.size(-1, 46));
        ui.gap(box, 10);

        EditText idInput = styledField(tr("ID de 9 dígitos", "9-digit ID"),
                InputType.TYPE_CLASS_NUMBER);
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
                techRow.addView(pillButton("@" + t.username, 0xFFE8F1FD, BLUE,
                        () -> userInput.setText(t.username)));
                techRow.addView(new View(activity), ui.size(6, 1));
            }
            techScroll.addView(techRow);
            box.addView(techScroll);
            ui.gap(box, 10);
        }

        Spinner permSpinner = new Spinner(activity);
        ArrayAdapter<String> permAdapter = new ArrayAdapter<>(activity,
                android.R.layout.simple_spinner_dropdown_item,
                new String[]{
                        tr("Solo ver y conectar", "View & connect only"),
                        tr("Puede ver, conectar y editar", "Can view, connect & edit")
                });
        permSpinner.setAdapter(permAdapter);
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
            selectedFolderId = 0;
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

    private TextView badge(String label, int bgColor, int fgColor) {
        TextView tv = ui.text(label, 11, true);
        tv.setTextColor(fgColor);
        tv.setPadding(ui.dp(8), ui.dp(3), ui.dp(8), ui.dp(3));
        tv.setBackground(ui.background(bgColor, 8));
        return tv;
    }

    private TextView folderChip(String label, boolean active, boolean shared, Runnable click) {
        TextView tv = ui.text(label, 13, active);
        tv.setTextColor(active ? Color.WHITE : (shared ? 0xFF1D4ED8 : INK));
        tv.setPadding(ui.dp(12), ui.dp(8), ui.dp(12), ui.dp(8));
        GradientDrawable bg = ui.background(active ? BLUE : Color.WHITE, 18);
        bg.setStroke(ui.dp(1), active ? BLUE : LINE);
        tv.setBackground(bg);
        tv.setClickable(true);
        tv.setFocusable(true);
        tv.setOnClickListener(v -> click.run());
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
