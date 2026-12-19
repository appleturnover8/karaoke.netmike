// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 appleturnover8
// JNI bindings for io.github.appleturnover8.netmike.NetMikeNative (the same class on Android and the desktop JVM).
// A session handle is a PhoneSession*; Kotlin must stop feeding audio before calling destroy().

#include "phone_session.hh"
#include "colours.hh"
#include "protocol.hh"

#include <rtc/rtc.hpp>

#include <jni.h>

#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef __ANDROID__
#include <android/log.h>
#endif

using netmike::PhoneSession;

namespace {
	/// To logcat (tag NetMike) on Android, else to stderr; prefixed with "Net Mike: " on the desktop unless bare
	void platformLog(std::string const& msg, bool bare = false) {
#ifdef __ANDROID__
		(void)bare;
		__android_log_write(ANDROID_LOG_INFO, "NetMike", msg.c_str());
#else
		std::fprintf(stderr, "%s%s\n", bare ? "" : "Net Mike: ", msg.c_str());
#endif
	}

	std::string toString(JNIEnv* env, jstring s) {
		if (!s) return {};
		char const* chars = env->GetStringUTFChars(s, nullptr);
		if (!chars) return {};
		std::string out(chars);
		env->ReleaseStringUTFChars(s, chars);
		return out;
	}

	jobjectArray toArray(JNIEnv* env, std::vector<std::string> const& strings) {
		jclass stringClass = env->FindClass("java/lang/String");
		jobjectArray arr = env->NewObjectArray(static_cast<jsize>(strings.size()), stringClass, nullptr);
		for (std::size_t i = 0; arr && i < strings.size(); ++i) {
			jstring s = env->NewStringUTF(strings[i].c_str());
			env->SetObjectArrayElement(arr, static_cast<jsize>(i), s);
			env->DeleteLocalRef(s);
		}
		return arr;
	}

	void throwJava(JNIEnv* env, char const* className, std::string const& msg) {
		if (jclass c = env->FindClass(className)) env->ThrowNew(c, msg.c_str());
	}

	PhoneSession& session(jlong handle) { return *reinterpret_cast<PhoneSession*>(handle); }
}

extern "C" {

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM*, void*) {
	platformLog(std::string("Net Mike version ") + netmike::version(), true);
	rtc::InitLogger(rtc::LogLevel::Warning, [](rtc::LogLevel, std::string msg) { platformLog("[rtc] " + msg); });
	return JNI_VERSION_1_6;
}

/// A scanned pairing QR code (URI) or a typed pairing code: [normalised code, hub name, error]. The code is empty,
/// and error says why, if text is neither.
JNIEXPORT jobjectArray JNICALL Java_io_github_appleturnover8_netmike_NetMikeNative_parsePairing(JNIEnv* env, jobject, jstring text) {
	std::string error;
	auto info = netmike::parsePairing(toString(env, text), error);
	return info ? toArray(env, {info->code, info->hubName, ""}) : toArray(env, {"", "", error});
}

/// Net Mike's version, "x.y.z"
JNIEXPORT jstring JNICALL Java_io_github_appleturnover8_netmike_NetMikeNative_version(JNIEnv* env, jobject) {
	return env->NewStringUTF(netmike::version());
}

/// The colours the app offers, in order: [id, label, RRGGBB in hex, id, label, ...]. On the wire a phone sends the
/// RGB value ("#rrggbb"), so it may ask for any colour.
JNIEXPORT jobjectArray JNICALL Java_io_github_appleturnover8_netmike_NetMikeNative_colours(JNIEnv* env, jobject) {
	std::vector<std::string> out;
	for (netmike::Colour const& c: netmike::kColours) {
		char hex[8];
		std::snprintf(hex, sizeof hex, "%06X", static_cast<unsigned>(c.rgb));
		out.insert(out.end(), {c.id, c.label, hex});
	}
	return toArray(env, out);
}

/// Starts listening. Throws IllegalArgumentException (bad code/options) or IllegalStateException (cannot listen).
JNIEXPORT jlong JNICALL Java_io_github_appleturnover8_netmike_NetMikeNative_create(JNIEnv* env, jobject, jstring code, jstring name,
  jstring colour, jint port, jdouble sampleRate, jboolean advertise, jboolean muted) {
	netmike::PhoneOptions opt;
	opt.code = toString(env, code);
	opt.name = toString(env, name);
	opt.colour = toString(env, colour);
	if (port < 0 || port > 65535) { throwJava(env, "java/lang/IllegalArgumentException", "bad port"); return 0; }
	opt.port = static_cast<std::uint16_t>(port);
	opt.sampleRate = sampleRate;
	opt.advertise = advertise;
	opt.muted = muted;
	try {
		return reinterpret_cast<jlong>(new PhoneSession(opt));
	} catch (std::invalid_argument const& e) {
		throwJava(env, "java/lang/IllegalArgumentException", e.what());
	} catch (std::exception const& e) {
		throwJava(env, "java/lang/IllegalStateException", e.what());
	}
	return 0;
}

JNIEXPORT void JNICALL Java_io_github_appleturnover8_netmike_NetMikeNative_destroy(JNIEnv*, jobject, jlong handle) {
	delete reinterpret_cast<PhoneSession*>(handle);
}

/// samples[0..count) at the session's sample rate; lastSampleNanos on the CLOCK_MONOTONIC timebase (System.nanoTime).
JNIEXPORT void JNICALL Java_io_github_appleturnover8_netmike_NetMikeNative_feed(JNIEnv* env, jobject, jlong handle,
  jfloatArray samples, jint count, jlong lastSampleNanos) {
	if (!handle || !samples || count <= 0 || count > env->GetArrayLength(samples)) return;
	thread_local std::vector<float> buf;
	buf.resize(static_cast<std::size_t>(count));
	env->GetFloatArrayRegion(samples, 0, count, buf.data());
	session(handle).feed(buf.data(), buf.size(), static_cast<std::int64_t>(lastSampleNanos / 1000));
}

JNIEXPORT void JNICALL Java_io_github_appleturnover8_netmike_NetMikeNative_setMuted(JNIEnv*, jobject, jlong handle, jboolean muted) {
	session(handle).setMuted(muted);
}

JNIEXPORT void JNICALL Java_io_github_appleturnover8_netmike_NetMikeNative_setHighBitrate(JNIEnv*, jobject, jlong handle, jboolean high) {
	session(handle).setHighBitrate(high);
}

JNIEXPORT void JNICALL Java_io_github_appleturnover8_netmike_NetMikeNative_setMinLevel(JNIEnv*, jobject, jlong handle, jfloat db) {
	session(handle).setMinLevel(db);
}

/// [state, hub, assigned colour, last error, mode ("pitch"/"audio"/"idle"), muted ("true"/"false")]
JNIEXPORT jobjectArray JNICALL Java_io_github_appleturnover8_netmike_NetMikeNative_statusText(JNIEnv* env, jobject, jlong handle) {
	auto st = session(handle).status();
	return toArray(env, {netmike::toString(st.state), st.hub, st.colour, st.error, netmike::toString(st.mode), st.muted ? "true" : "false"});
}

/// [port, slot, freq Hz, stable dB, peak dB, pitch frames sent, audio packets sent, too quiet (1/0)]
JNIEXPORT jdoubleArray JNICALL Java_io_github_appleturnover8_netmike_NetMikeNative_statusNumbers(JNIEnv* env, jobject, jlong handle) {
	auto st = session(handle).status();
	jdouble values[] = {static_cast<jdouble>(st.port), static_cast<jdouble>(st.slot), st.freq, st.stableDb, st.peakDb,
	  static_cast<jdouble>(st.framesSent), static_cast<jdouble>(st.audioPacketsSent), st.tooQuiet ? 1.0 : 0.0};
	constexpr jsize n = sizeof values / sizeof values[0];
	jdoubleArray arr = env->NewDoubleArray(n);
	if (arr) env->SetDoubleArrayRegion(arr, 0, n, values);
	return arr;
}

JNIEXPORT jobjectArray JNICALL Java_io_github_appleturnover8_netmike_NetMikeNative_drainLog(JNIEnv* env, jobject, jlong handle) {
	auto lines = session(handle).drainLog();
	for (auto const& line: lines) platformLog(line);
	return toArray(env, lines);
}

}  // extern "C"
