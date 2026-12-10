package io.github.rockinchaos.capacitor.nodejs;

import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.AssetManager;
import android.os.Build;
import androidx.annotation.Nullable;
import com.getcapacitor.JSArray;
import com.getcapacitor.JSObject;
import com.getcapacitor.Logger;
import com.getcapacitor.PluginCall;
import java.io.IOException;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.Map;
import java.util.Objects;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

public class CapacitorNodeJS {

    private PackageInfo packageInfo;
    private final Context context;
    private final SharedPreferences preferences;
    private final CapacitorNodeJSPlugin.PluginEventNotifier eventNotifier;
    private static final EngineStatus engineStatus = new EngineStatus();
    private static NodeProcess nodeProcess;

    protected CapacitorNodeJS(Context context, CapacitorNodeJSPlugin.PluginEventNotifier eventNotifier) {
        this.context = context;
        this.preferences = context.getSharedPreferences(CapacitorNodeJSPlugin.PREFS_TAG, Context.MODE_PRIVATE);
        this.eventNotifier = eventNotifier;

        if (nodeProcess == null) {
            nodeProcess = new NodeProcess(new ReceiveCallback());
        } else {
            nodeProcess.setReceiveCallback(new ReceiveCallback());
        }

        try {
            final PackageManager packageManager = context.getPackageManager();
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                this.packageInfo = packageManager.getPackageInfo(context.getPackageName(), PackageManager.PackageInfoFlags.of(0));
            } else {
                //noinspection deprecation
                this.packageInfo = packageManager.getPackageInfo(context.getPackageName(), 0);
            }
        } catch (PackageManager.NameNotFoundException e) {
            Logger.error(CapacitorNodeJSPlugin.LOGGER_TAG, "Failed to get the application's package information.", e);
        }
    }

    private static class EngineStatus {

        private enum State {
            IDLE,
            STARTING,
            READY,
            TERMINATED
        }

        private final ArrayList<PluginCall> whenEngineReadyListeners = new ArrayList<>();
        private State state = State.IDLE;

        protected synchronized boolean tryStart() {
            if (state != State.IDLE) {
                return false;
            }

            state = State.STARTING;
            return true;
        }

        protected void setFailed() {
            settleReadyListeners(State.IDLE, "The Node.js engine failed to start.");
        }

        protected void setReady() {
            settleReadyListeners(State.READY, null);
        }

        protected void setTerminated() {
            settleReadyListeners(State.TERMINATED, getError(State.TERMINATED));
        }

        // Resolves the pending whenReady() calls, or rejects them when a rejection message is given.
        private void settleReadyListeners(State newState, @Nullable String rejectionMessage) {
            final ArrayList<PluginCall> listeners;
            synchronized (this) {
                state = newState;
                listeners = new ArrayList<>(whenEngineReadyListeners);
                whenEngineReadyListeners.clear();
            }

            for (PluginCall call : listeners) {
                if (rejectionMessage == null) {
                    call.resolve();
                } else {
                    call.reject(rejectionMessage);
                }
            }
        }

        protected synchronized boolean canReceiveMessages() {
            return state == State.STARTING || state == State.READY;
        }

        protected void resolveWhenReady(PluginCall call) {
            final String error;
            synchronized (this) {
                if (state == State.STARTING) {
                    whenEngineReadyListeners.add(call);
                    return;
                }
                error = getError(state);
            }

            if (error == null) {
                call.resolve();
            } else {
                call.reject(error);
            }
        }

        @Nullable
        protected synchronized String getSendError() {
            return getError(state);
        }

        @Nullable
        private static String getError(State state) {
            return switch (state) {
                case IDLE -> "The Node.js engine has not been started yet.";
                case STARTING -> "The Node.js engine is not ready yet.";
                case READY -> null;
                case TERMINATED -> "The Node.js engine has stopped.";
            };
        }
    }

    protected void startEngine(
        @Nullable PluginCall call,
        String projectDir,
        @Nullable String mainFile,
        String[] args,
        Map<String, String> env
    ) {
        final var callWrapper = new Object() {
            public void resolve() {
                if (call != null) {
                    call.resolve();
                }
            }

            public void reject(String message) {
                if (call != null) {
                    call.reject(message);
                } else {
                    Logger.debug(CapacitorNodeJSPlugin.LOGGER_TAG, message);
                }
            }

            public void reject(String message, Exception e) {
                if (call != null) {
                    call.reject(message, e);
                } else {
                    Logger.error(CapacitorNodeJSPlugin.LOGGER_TAG, message, e);
                }
            }
        };

        if (!engineStatus.tryStart()) {
            callWrapper.reject("The Node.js engine has already been started.");
            return;
        }

        Thread engine = new Thread(() -> {
            final String filesPath = context.getFilesDir().getAbsolutePath();
            final String cachePath = context.getCacheDir().getAbsolutePath();

            final String basePath = FileOperations.CombinePath(filesPath, "nodejs");
            final String projectPath = FileOperations.CombinePath(basePath, "public");
            final String modulesPath = FileOperations.CombinePath(basePath, "builtin_modules");
            final String dataPath = FileOperations.CombinePath(basePath, "data");

            final boolean copyNodeProjectSuccess = copyNodeProjectFromAPK(projectDir, projectPath, modulesPath);
            if (!copyNodeProjectSuccess) {
                engineStatus.setFailed();
                callWrapper.reject("Unable to copy the Node.js project from APK.");
                return;
            }

            if (!FileOperations.ExistsPath(projectPath)) {
                engineStatus.setFailed();
                callWrapper.reject("Unable to access the Node.js project. (No such directory)");
                return;
            }

            final boolean createDataDirSuccess = FileOperations.CreateDir(dataPath);
            if (!createDataDirSuccess) {
                Logger.debug(CapacitorNodeJSPlugin.LOGGER_TAG, "Unable to create a directory for persistent data storage.");
            }

            final String projectPackageJsonPath = FileOperations.CombinePath(projectPath, "package.json");

            String projectMainFile = "index.js";
            if (mainFile != null && !mainFile.isEmpty()) {
                projectMainFile = mainFile;
            } else if (FileOperations.ExistsPath(projectPackageJsonPath)) {
                try {
                    final String projectPackageJsonData = FileOperations.ReadFileFromPath(projectPackageJsonPath);
                    final JSONObject projectPackageJson = new JSONObject(projectPackageJsonData);
                    final String projectPackageJsonMainFile = projectPackageJson.optString("main");

                    if (!projectPackageJsonMainFile.isEmpty()) {
                        projectMainFile = projectPackageJsonMainFile;
                    }
                } catch (JSONException | IOException e) {
                    engineStatus.setFailed();
                    callWrapper.reject("Failed to read the package.json file of the Node.js project.", e);
                    return;
                }
            }

            final String projectMainPath = FileOperations.CombinePath(projectPath, projectMainFile);

            if (!FileOperations.ExistsPath(projectMainPath)) {
                engineStatus.setFailed();
                callWrapper.reject("Unable to access main script of the Node.js project. (No such file)");
                return;
            }

            final String modulesPaths = FileOperations.CombineEnv(projectPath, modulesPath);

            final Map<String, String> nodeEnv = new HashMap<>();
            nodeEnv.put("DATADIR", dataPath);
            nodeEnv.put("NODE_PATH", modulesPaths);
            nodeEnv.putAll(env);

            callWrapper.resolve();
            try {
                final int exitCode = nodeProcess.start(projectMainPath, args, nodeEnv, cachePath);
                Logger.debug(CapacitorNodeJSPlugin.LOGGER_TAG, "The Node.js engine exited with code " + exitCode + ".");
            } finally {
                engineStatus.setTerminated();
            }
        }, "CapacitorNodeJS");

        engine.start();
    }

    protected void resolveWhenReady(PluginCall call) {
        engineStatus.resolveWhenReady(call);
    }

    protected void sendMessage(PluginCall call) {
        final String sendError = engineStatus.getSendError();
        if (sendError != null) {
            call.reject(sendError);
            return;
        }

        final String eventName = call.getString("eventName");
        final JSArray args = call.getArray("args", new JSArray());

        sendMessage(CapacitorNodeJSPlugin.CHANNEL_NAME_EVENT, eventName, args);

        call.resolve();
    }

    protected void sendMessage(String channelName, String eventName, JSArray args) {
        if (!engineStatus.canReceiveMessages() || eventName == null || args == null) return;

        final JSObject data = new JSObject();
        data.put("eventName", eventName);
        data.put("args", args);

        final String channelMessage = data.toString();

        nodeProcess.send(channelName, channelMessage);
    }

    class ReceiveCallback implements NodeProcess.ReceiveCallback {

        @Override
        public void receive(String channelName, String message) {
            receiveMessage(channelName, message);
        }
    }

    protected void receiveMessage(String channelName, String channelMessage) {
        try {
            final JSObject payload = new JSObject(channelMessage);

            final String eventName = payload.getString("eventName");
            final JSONArray args = payload.getJSONArray("args");

            if (Objects.equals(channelName, CapacitorNodeJSPlugin.CHANNEL_NAME_APP) && Objects.equals(eventName, "ready")) {
                engineStatus.setReady();
            } else if (Objects.equals(channelName, CapacitorNodeJSPlugin.CHANNEL_NAME_EVENT)) {
                eventNotifier.channelReceive(eventName, args);
            }
        } catch (JSONException e) {
            Logger.error(CapacitorNodeJSPlugin.LOGGER_TAG, "Failed to deserialize received data from the Node.js process.", e);
        }
    }

    private boolean copyNodeProjectFromAPK(String projectDir, String projectPath, String modulesPath) {
        final String nodeAssetDir = FileOperations.CombinePath("public", projectDir);
        final String modulesAssetDir = FileOperations.CombinePath("builtin_modules");
        final AssetManager assetManager = context.getAssets();

        final boolean appUpdated = isAppUpdated();

        if (appUpdated && FileOperations.ExistsPath(projectPath) && !FileOperations.DeleteDir(projectPath)) {
            return false;
        }

        if (appUpdated && FileOperations.ExistsPath(modulesPath) && !FileOperations.DeleteDir(modulesPath)) {
            return false;
        }

        if (!FileOperations.ExistsPath(projectPath) && !FileOperations.CopyAssetDir(assetManager, nodeAssetDir, projectPath)) {
            return false;
        }

        if (!FileOperations.ExistsPath(modulesPath) && !FileOperations.CopyAssetDir(assetManager, modulesAssetDir, modulesPath)) {
            return false;
        }

        saveAppUpdateTime();
        return true;
    }

    private boolean isAppUpdated() {
        if (packageInfo == null) {
            return true;
        }

        final long previousLastUpdateTime = preferences.getLong(CapacitorNodeJSPlugin.PREFS_APP_UPDATED_TIME, 0);
        final long lastUpdateTime = packageInfo.lastUpdateTime;
        return lastUpdateTime != previousLastUpdateTime;
    }

    private void saveAppUpdateTime() {
        if (packageInfo == null) {
            return;
        }

        final long lastUpdateTime = packageInfo.lastUpdateTime;
        final SharedPreferences.Editor editor = preferences.edit();
        editor.putLong(CapacitorNodeJSPlugin.PREFS_APP_UPDATED_TIME, lastUpdateTime);
        editor.apply();
    }
}
