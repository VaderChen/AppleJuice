/* ---- Windows.Media.SpeechSynthesis：SpeechSynthesizer、VoiceInformation、SpeechSynthesizerOptions、SpeechSynthesisStream ----
   語音清單與合成交給宿主服務 applejuice-speech-host.dll（macOS 為 AVSpeechSynthesizer）。合成在宿主執行緒進行，
   本檔的背景執行緒輪詢完成後取回 audio/wav，包成 IRandomAccessStreamWithContentType 完成 IAsyncOperation。
   預設語音依 Speech_OneCore 的 DefaultTokenId，其次依使用者地區設定挑選宿主為該語言選定的語音。 */

UINT32 __cdecl SpeechVoiceList(WCHAR *buffer, UINT32 capacity);
#define SPEECH_LIST_PENDING 0xffffffffU /* 宿主仍在列舉語音：稍後重試 */
UINT32 __cdecl SpeechBegin(const WCHAR *text, UINT32 length, const WCHAR *voice, UINT32 flags, UINT32 volume, UINT32 rate,
                           UINT32 pitch);
HRESULT __cdecl SpeechStatus(UINT32 job, UINT32 *bytes);
UINT32 __cdecl SpeechRead(UINT32 job, UINT32 offset, BYTE *buffer, UINT32 capacity);
UINT32 __cdecl SpeechEnd(UINT32 job);

#ifndef RO_E_CLOSED
#define RO_E_CLOSED ((HRESULT)0x80000013)
#endif
#define SPEECH_CANCELED ((HRESULT)0x800704C7) /* HRESULT_FROM_WIN32(ERROR_CANCELLED) */

static const GUID iid_speech_synth = {0xce9f7c76, 0x97f4, 0x4ced, {0xad, 0x68, 0xd5, 0x1c, 0x45, 0x8e, 0x45, 0xc6}};
static const GUID iid_speech_synth2 = {0xa7c5ecb2, 0x4339, 0x4d6a, {0xbb, 0xf8, 0xc7, 0xa4, 0xf1, 0x54, 0x4c, 0x2e}};
static const GUID iid_voice_info = {0xb127d6a4, 0x1291, 0x4604, {0xaa, 0x9c, 0x83, 0x13, 0x40, 0x83, 0x35, 0x2c}};
static const GUID iid_speech_options = {0xa0e23871, 0xcc3d, 0x43c9, {0x91, 0xb1, 0xee, 0x18, 0x53, 0x24, 0xd8, 0x3d}};
static const GUID iid_speech_options2 = {0x1cbef60e, 0x119c, 0x4bed, {0xb1, 0x18, 0xd2, 0x50, 0xc3, 0xa2, 0x57, 0x93}};
static const GUID iid_speech_options3 = {0x401ed877, 0x902c, 0x4814, {0xa5, 0x82, 0xa5, 0xd0, 0xc0, 0x76, 0x9f, 0xa8}};
static const GUID iid_installed_voices = {0x7d526ecc, 0x7533, 0x4c3f, {0x85, 0xbe, 0x88, 0x8c, 0x2b, 0xae, 0xeb, 0xdc}};
static const GUID iid_installed_voices2 = {0x64255f2e, 0x358d, 0x4058, {0xbe, 0x9a, 0xfd, 0x3f, 0xcb, 0x42, 0x35, 0x30}};
static const GUID iid_speech_stream = {0x83e46e93, 0x244c, 0x4622, {0xba, 0x0b, 0x62, 0x29, 0xc4, 0xd0, 0xd6, 0x5d}};
static const GUID iid_ras_content = {0xcc254827, 0x4b3d, 0x438f, {0x92, 0x32, 0x10, 0xc7, 0x6b, 0xc7, 0xe0, 0x38}};
static const GUID iid_ras = {0x905a0fe1, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};
static const GUID iid_input_stream = {0x905a0fe2, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};
static const GUID iid_output_stream = {0x905a0fe6, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};
static const GUID iid_closable = {0x30d5a829, 0x7fa4, 0x4026, {0x83, 0xbb, 0xd7, 0x5b, 0xae, 0x4e, 0xa9, 0x9e}};
static const GUID iid_content_type = {0x97d098a5, 0x3b99, 0x4de9, {0x88, 0xa5, 0xe1, 0x1d, 0x2f, 0x50, 0xc7, 0x95}};
static const GUID vv_voice = {0xee8d63ce, 0x51ac, 0x5984, {0x89, 0x1b, 0xd2, 0x32, 0xfa, 0x7f, 0x64, 0x53}};
static const GUID it_voice = {0x3c33bb52, 0xbd98, 0x5c8c, {0xad, 0xee, 0xee, 0x8d, 0xa0, 0x62, 0x8e, 0xfc}};
static const GUID ir_voice = {0x12d40a27, 0xae8d, 0x5fb0, {0x8f, 0xed, 0x00, 0x16, 0x5d, 0x59, 0xc6, 0xab}};
static const GUID vv_marker = {0xb543562c, 0x02b1, 0x5824, {0x80, 0xa8, 0x98, 0x54, 0x13, 0x0c, 0xda, 0xdd}};
static const GUID it_marker = {0xa1c0a397, 0x0364, 0x5e4c, {0x9d, 0xca, 0x7c, 0xd7, 0x01, 0x1b, 0xd1, 0x14}};
static const GUID ir_marker = {0xf464661e, 0x88bc, 0x5cea, {0x93, 0xcd, 0x0c, 0x12, 0x3f, 0x17, 0xd2, 0x58}};
static const GUID ao_speech_stream = {0xdf9d48ad, 0x9cea, 0x560c, {0x9e, 0xdc, 0xcb, 0x88, 0x52, 0xcb, 0x55, 0xe3}};
static const GUID ao_boolean = {0xcdb5efb3, 0x5788, 0x509d, {0x9b, 0xe1, 0x71, 0xcc, 0xb8, 0xa3, 0x36, 0x2a}};
VECTOR_TYPE(voice, L"Windows.Media.SpeechSynthesis.VoiceInformation", FALSE)
VECTOR_TYPE(marker, L"Windows.Media.IMediaMarker", FALSE)

#define SPEECH_INSPECTABLE                                                                                             \
    HRESULT(STDMETHODCALLTYPE *QueryInterface)(void *, REFIID, void **);                                               \
    ULONG(STDMETHODCALLTYPE *AddRef)(void *);                                                                          \
    ULONG(STDMETHODCALLTYPE *Release)(void *);                                                                         \
    HRESULT(STDMETHODCALLTYPE *GetIids)(void *, ULONG *, IID **);                                                      \
    HRESULT(STDMETHODCALLTYPE *GetRuntimeClassName)(void *, HSTRING *);                                                \
    HRESULT(STDMETHODCALLTYPE *GetTrustLevel)(void *, TrustLevel *);
typedef struct {
    SPEECH_INSPECTABLE
} SpeechInspectableVtbl;
typedef struct {
    SPEECH_INSPECTABLE
    HRESULT(STDMETHODCALLTYPE *get_DisplayName)(void *, HSTRING *);
    HRESULT(STDMETHODCALLTYPE *get_Id)(void *, HSTRING *);
    HRESULT(STDMETHODCALLTYPE *get_Language)(void *, HSTRING *);
    HRESULT(STDMETHODCALLTYPE *get_Description)(void *, HSTRING *);
    HRESULT(STDMETHODCALLTYPE *get_Gender)(void *, INT32 *);
} SpeechVoiceVtbl;
typedef struct {
    SPEECH_INSPECTABLE
    HRESULT(STDMETHODCALLTYPE *SynthesizeTextToStreamAsync)(void *, HSTRING, void **);
    HRESULT(STDMETHODCALLTYPE *SynthesizeSsmlToStreamAsync)(void *, HSTRING, void **);
    HRESULT(STDMETHODCALLTYPE *put_Voice)(void *, void *);
    HRESULT(STDMETHODCALLTYPE *get_Voice)(void *, void **);
} SpeechSynthVtbl;
typedef struct {
    SPEECH_INSPECTABLE
    HRESULT(STDMETHODCALLTYPE *get_Options)(void *, void **);
} SpeechSynth2Vtbl;
typedef struct {
    SPEECH_INSPECTABLE
    HRESULT(STDMETHODCALLTYPE *Close)(void *);
} SpeechClosableVtbl;
typedef struct {
    SPEECH_INSPECTABLE
    HRESULT(STDMETHODCALLTYPE *get_IncludeWordBoundaryMetadata)(void *, boolean *);
    HRESULT(STDMETHODCALLTYPE *put_IncludeWordBoundaryMetadata)(void *, boolean);
    HRESULT(STDMETHODCALLTYPE *get_IncludeSentenceBoundaryMetadata)(void *, boolean *);
    HRESULT(STDMETHODCALLTYPE *put_IncludeSentenceBoundaryMetadata)(void *, boolean);
} SpeechOptionsVtbl;
typedef struct {
    SPEECH_INSPECTABLE
    HRESULT(STDMETHODCALLTYPE *get_AudioVolume)(void *, DOUBLE *);
    HRESULT(STDMETHODCALLTYPE *put_AudioVolume)(void *, DOUBLE);
    HRESULT(STDMETHODCALLTYPE *get_SpeakingRate)(void *, DOUBLE *);
    HRESULT(STDMETHODCALLTYPE *put_SpeakingRate)(void *, DOUBLE);
    HRESULT(STDMETHODCALLTYPE *get_AudioPitch)(void *, DOUBLE *);
    HRESULT(STDMETHODCALLTYPE *put_AudioPitch)(void *, DOUBLE);
} SpeechOptions2Vtbl;
typedef struct {
    SPEECH_INSPECTABLE
    HRESULT(STDMETHODCALLTYPE *get_AppendedSilence)(void *, INT32 *);
    HRESULT(STDMETHODCALLTYPE *put_AppendedSilence)(void *, INT32);
    HRESULT(STDMETHODCALLTYPE *get_PunctuationSilence)(void *, INT32 *);
    HRESULT(STDMETHODCALLTYPE *put_PunctuationSilence)(void *, INT32);
} SpeechOptions3Vtbl;
typedef struct {
    SPEECH_INSPECTABLE
    HRESULT(STDMETHODCALLTYPE *get_AllVoices)(void *, void **);
    HRESULT(STDMETHODCALLTYPE *get_DefaultVoice)(void *, void **);
} SpeechInstalledVtbl;
typedef struct {
    SPEECH_INSPECTABLE
    HRESULT(STDMETHODCALLTYPE *TrySetDefaultVoiceAsync)(void *, void *, void **);
} SpeechInstalled2Vtbl;
typedef struct {
    SPEECH_INSPECTABLE
    HRESULT(STDMETHODCALLTYPE *put_Completed)(void *, IUnknown *);
    HRESULT(STDMETHODCALLTYPE *get_Completed)(void *, IUnknown **);
    HRESULT(STDMETHODCALLTYPE *GetResults)(void *, void *);
} SpeechAsyncVtbl;
typedef struct {
    SPEECH_INSPECTABLE
    HRESULT(STDMETHODCALLTYPE *get_Id)(void *, UINT32 *);
    HRESULT(STDMETHODCALLTYPE *get_Status)(void *, AsyncStatus *);
    HRESULT(STDMETHODCALLTYPE *get_ErrorCode)(void *, HRESULT *);
    HRESULT(STDMETHODCALLTYPE *Cancel)(void *);
    HRESULT(STDMETHODCALLTYPE *Close)(void *);
} SpeechInfoVtbl;
typedef struct {
    SPEECH_INSPECTABLE
    HRESULT(STDMETHODCALLTYPE *get_Size)(void *, UINT64 *);
    HRESULT(STDMETHODCALLTYPE *put_Size)(void *, UINT64);
    HRESULT(STDMETHODCALLTYPE *GetInputStreamAt)(void *, UINT64, void **);
    HRESULT(STDMETHODCALLTYPE *GetOutputStreamAt)(void *, UINT64, void **);
    HRESULT(STDMETHODCALLTYPE *get_Position)(void *, UINT64 *);
    HRESULT(STDMETHODCALLTYPE *Seek)(void *, UINT64);
    HRESULT(STDMETHODCALLTYPE *CloneStream)(void *, void **);
    HRESULT(STDMETHODCALLTYPE *get_CanRead)(void *, boolean *);
    HRESULT(STDMETHODCALLTYPE *get_CanWrite)(void *, boolean *);
} SpeechRandomVtbl;
typedef struct {
    SPEECH_INSPECTABLE
    HRESULT(STDMETHODCALLTYPE *ReadAsync)(void *, void *, UINT32, INT32, void **);
} SpeechInputVtbl;
typedef struct {
    SPEECH_INSPECTABLE
    HRESULT(STDMETHODCALLTYPE *WriteAsync)(void *, void *, void **);
    HRESULT(STDMETHODCALLTYPE *FlushAsync)(void *, void **);
} SpeechOutputVtbl;
typedef struct {
    SPEECH_INSPECTABLE
    HRESULT(STDMETHODCALLTYPE *get_ContentType)(void *, HSTRING *);
} SpeechContentVtbl;
typedef struct {
    SPEECH_INSPECTABLE
    HRESULT(STDMETHODCALLTYPE *get_Markers)(void *, void **);
} SpeechMarkersVtbl;
#define SPEECH_VTBL(p, T) ((const T *)*(void **)(p))

/* ---- 宿主語音清單（程序內載入一次） ---- */
typedef struct {
    const WCHAR *host, *name, *language, *description;
    WCHAR *id;
    INT32 gender;
    BOOL preferred;
} SpeechVoice;
static const WCHAR speech_token_prefix[] = L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech_OneCore\\Voices\\Tokens\\";
static SpeechVoice *speech_voices;
static UINT32 speech_voice_count;
static INIT_ONCE speech_voice_once = INIT_ONCE_STATIC_INIT;
static const WCHAR *speech_next(const WCHAR *p) { return p + lstrlenW(p) + 1; }
static BOOL CALLBACK load_speech_voices(PINIT_ONCE once, void *parameter, void **context) {
    (void)once;
    (void)parameter;
    (void)context;
    /* 宿主在自己的執行緒列舉語音（平台列舉要 0.5～3 秒）：尚未就緒時回傳 SPEECH_LIST_PENDING，這裡睡眠後重試，
       其他執行緒照常執行。最多等 60 秒，逾時視為沒有宿主語音。 */
    UINT32 needed = SPEECH_LIST_PENDING;
    for (unsigned attempt = 0; attempt < 12000 && (needed = SpeechVoiceList(NULL, 0)) == SPEECH_LIST_PENDING; ++attempt)
        Sleep(5);
    if (needed == SPEECH_LIST_PENDING)
        needed = 0;
    WCHAR *text = needed ? alloc_zero(needed * sizeof(WCHAR)) : NULL;
    if (!text || SpeechVoiceList(text, needed) != needed) {
        dispose_memory(text);
        return TRUE; /* 沒有宿主語音：清單為空。 */
    }
    UINT32 count = 0;
    for (const WCHAR *p = text; *p;) {
        for (int field = 0; field < 5; ++field)
            p = speech_next(p);
        ++count;
    }
    SpeechVoice *voices = count ? alloc_zero(count * sizeof(SpeechVoice)) : NULL;
    if (!voices) {
        dispose_memory(text);
        return TRUE;
    }
    const SIZE_T prefix = ARRAYSIZE(speech_token_prefix) - 1;
    UINT32 used = 0;
    for (const WCHAR *p = text; *p && used < count;) {
        SpeechVoice *v = &voices[used];
        v->host = p;
        p = speech_next(p);
        v->name = p;
        p = speech_next(p);
        v->language = p;
        p = speech_next(p);
        v->description = p;
        p = speech_next(p);
        UINT32 flags = (UINT32)(p[0] - L'0');
        p = speech_next(p);
        v->gender = (flags & 1) ? 1 : 0; /* VoiceGender_Male = 0、VoiceGender_Female = 1 */
        v->preferred = (flags & 2) != 0;
        SIZE_T length = (SIZE_T)lstrlenW(v->host);
        v->id = alloc_zero((prefix + length + 1) * sizeof(WCHAR));
        if (!v->id)
            continue;
        copy_bytes(v->id, speech_token_prefix, prefix * sizeof(WCHAR));
        copy_bytes(v->id + prefix, v->host, length * sizeof(WCHAR));
        ++used;
    }
    speech_voices = voices;
    speech_voice_count = used;
    return TRUE;
}
static void ensure_speech_voices(void) { InitOnceExecuteOnce(&speech_voice_once, load_speech_voices, NULL, NULL); }
static BOOL speech_equal(const WCHAR *a, const WCHAR *b) { return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL; }
static UINT32 speech_find_id(const WCHAR *id) {
    for (UINT32 i = 0; i < speech_voice_count; ++i)
        if (speech_equal(speech_voices[i].id, id))
            return i;
    return UINT32_MAX;
}
/* 依語言挑選：完全相同語言的宿主預設語音 → 相同語言 → 相同主要語言。 */
static UINT32 speech_find_language(const WCHAR *language) {
    UINT32 exact = UINT32_MAX, primary = UINT32_MAX, primary_preferred = UINT32_MAX;
    SIZE_T base = 0;
    while (language[base] && language[base] != L'-')
        ++base;
    for (UINT32 i = 0; i < speech_voice_count; ++i) {
        const WCHAR *candidate = speech_voices[i].language;
        if (speech_equal(candidate, language)) {
            if (speech_voices[i].preferred)
                return i;
            if (exact == UINT32_MAX)
                exact = i;
        } else if (base && CompareStringOrdinal(candidate, (int)base, language, (int)base, TRUE) == CSTR_EQUAL &&
                   (!candidate[base] || candidate[base] == L'-')) {
            if (speech_voices[i].preferred && primary_preferred == UINT32_MAX)
                primary_preferred = i;
            if (primary == UINT32_MAX)
                primary = i;
        }
    }
    return exact != UINT32_MAX ? exact : primary_preferred != UINT32_MAX ? primary_preferred : primary;
}
static const WCHAR speech_default_key[] = L"Software\\Microsoft\\Speech_OneCore\\Voices";
static UINT32 speech_default_index(void) {
    ensure_speech_voices();
    if (!speech_voice_count)
        return UINT32_MAX;
    WCHAR token[512];
    DWORD bytes = sizeof(token);
    if (RegGetValueW(HKEY_CURRENT_USER, speech_default_key, L"DefaultTokenId", RRF_RT_REG_SZ, NULL, token, &bytes) == ERROR_SUCCESS) {
        UINT32 found = speech_find_id(token);
        if (found != UINT32_MAX)
            return found;
    }
    WCHAR locale[LOCALE_NAME_MAX_LENGTH];
    UINT32 found = GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH) ? speech_find_language(locale) : UINT32_MAX;
    if (found == UINT32_MAX)
        found = speech_find_language(L"en-US");
    return found != UINT32_MAX ? found : 0;
}

/* ---- VoiceInformation ---- */
typedef struct {
    Object base;
    UINT32 index;
} SpeechVoiceObject;
static const SpeechVoiceVtbl speech_voice_vt;
static const Binding speech_voice_bindings[] = {{&iid_voice_info, &speech_voice_vt}};
static HRESULT make_speech_voice(UINT32 index, void **out) {
    *out = NULL;
    if (index >= speech_voice_count)
        return E_INVALIDARG;
    SpeechVoiceObject *v = make_object(sizeof(SpeechVoiceObject), speech_voice_bindings, 1,
                                       L"Windows.Media.SpeechSynthesis.VoiceInformation", NULL);
    if (!v)
        return E_OUTOFMEMORY;
    v->index = index;
    return publish(&v->base, &iid_voice_info, out);
}
static const SpeechVoice *voice_of(void *s) { return &speech_voices[((SpeechVoiceObject *)owner(s))->index]; }
static HRESULT STDMETHODCALLTYPE voice_display(void *s, HSTRING *v) { return make_string(voice_of(s)->name, v); }
static HRESULT STDMETHODCALLTYPE voice_id(void *s, HSTRING *v) { return make_string(voice_of(s)->id, v); }
static HRESULT STDMETHODCALLTYPE voice_language(void *s, HSTRING *v) { return make_string(voice_of(s)->language, v); }
static HRESULT STDMETHODCALLTYPE voice_description(void *s, HSTRING *v) { return make_string(voice_of(s)->description, v); }
static HRESULT STDMETHODCALLTYPE voice_gender(void *s, INT32 *v) {
    CHECK_OUT(v);
    *v = voice_of(s)->gender;
    return S_OK;
}
static const SpeechVoiceVtbl speech_voice_vt = {GENERIC_SLOTS, voice_display, voice_id, voice_language, voice_description, voice_gender};
/* 其他實作的 IVoiceInformation 依 Id 對應到宿主語音。 */
static UINT32 speech_voice_index(void *voice) {
    if (!voice)
        return UINT32_MAX;
    if (*(const void **)voice == &speech_voice_vt)
        return ((SpeechVoiceObject *)owner(voice))->index;
    HSTRING id = NULL;
    if (FAILED(SPEECH_VTBL(voice, SpeechVoiceVtbl)->get_Id(voice, &id)))
        return UINT32_MAX;
    UINT32 found = speech_find_id(WindowsGetStringRawBuffer(id, NULL));
    WindowsDeleteString(id);
    return found;
}

/* ---- 可等待的 IAsyncOperation<T>：結果為物件或 boolean ---- */
typedef struct {
    Object base;
    Binding binding[2];
    SRWLOCK lock;
    AsyncStatus status;
    HRESULT error;
    IUnknown *result;
    boolean value;
    IUnknown *handler;
    LONG assigned, closed;
    UINT32 id, job;
} SpeechAsync;
static void destroy_speech_async(Object *o) {
    SpeechAsync *a = (SpeechAsync *)o;
    if (a->result)
        IUnknown_Release(a->result);
    if (a->handler)
        IUnknown_Release(a->handler);
}
static void speech_notify(SpeechAsync *a, IUnknown *handler, AsyncStatus status) {
    ((const AsyncHandlerVtbl *)*(void **)handler)->Invoke(handler, &a->base.view[0], status);
}
/* 結果引用移交給作業；作業已結束（例如已取消）時釋放。 */
static void speech_complete(SpeechAsync *a, AsyncStatus status, HRESULT error, IUnknown *result, boolean value) {
    AcquireSRWLockExclusive(&a->lock);
    if (a->status != Started) {
        ReleaseSRWLockExclusive(&a->lock);
        if (result)
            IUnknown_Release(result);
        return;
    }
    a->status = status;
    a->error = error;
    a->result = result;
    a->value = value;
    IUnknown *handler = a->handler;
    if (handler)
        IUnknown_AddRef(handler);
    ReleaseSRWLockExclusive(&a->lock);
    if (handler) {
        speech_notify(a, handler, status);
        IUnknown_Release(handler);
    }
}
static HRESULT STDMETHODCALLTYPE speech_put_completed(void *s, IUnknown *handler) {
    SpeechAsync *a = (SpeechAsync *)owner(s);
    if (!handler)
        return E_INVALIDARG;
    AcquireSRWLockExclusive(&a->lock);
    if (a->closed) {
        ReleaseSRWLockExclusive(&a->lock);
        return E_ILLEGAL_METHOD_CALL;
    }
    if (a->assigned) {
        ReleaseSRWLockExclusive(&a->lock);
        return E_ILLEGAL_DELEGATE_ASSIGNMENT;
    }
    a->assigned = 1;
    IUnknown_AddRef(handler);
    a->handler = handler;
    AsyncStatus status = a->status;
    ReleaseSRWLockExclusive(&a->lock);
    /* 已結束的作業在指定處理常式時立即通知。 */
    if (status != Started)
        speech_notify(a, handler, status);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE speech_get_completed(void *s, IUnknown **out) {
    SpeechAsync *a = (SpeechAsync *)owner(s);
    CHECK_OUT(out);
    AcquireSRWLockShared(&a->lock);
    *out = a->handler;
    if (*out)
        IUnknown_AddRef(*out);
    HRESULT hr = a->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
    ReleaseSRWLockShared(&a->lock);
    return hr;
}
static HRESULT speech_results_state(SpeechAsync *a) {
    if (a->closed)
        return E_ILLEGAL_METHOD_CALL;
    if (a->status == Error)
        return a->error;
    return a->status == Completed ? S_OK : E_ILLEGAL_METHOD_CALL;
}
static HRESULT STDMETHODCALLTYPE speech_results_object(void *s, void *out) {
    SpeechAsync *a = (SpeechAsync *)owner(s);
    CHECK_OUT(out);
    *(void **)out = NULL;
    AcquireSRWLockShared(&a->lock);
    HRESULT hr = speech_results_state(a);
    if (SUCCEEDED(hr) && a->result) {
        IUnknown_AddRef(a->result);
        *(void **)out = a->result;
    }
    ReleaseSRWLockShared(&a->lock);
    return hr;
}
static HRESULT STDMETHODCALLTYPE speech_results_boolean(void *s, void *out) {
    SpeechAsync *a = (SpeechAsync *)owner(s);
    CHECK_OUT(out);
    *(boolean *)out = FALSE;
    AcquireSRWLockShared(&a->lock);
    HRESULT hr = speech_results_state(a);
    if (SUCCEEDED(hr))
        *(boolean *)out = a->value;
    ReleaseSRWLockShared(&a->lock);
    return hr;
}
static HRESULT STDMETHODCALLTYPE speech_info_id(void *s, UINT32 *out) {
    SpeechAsync *a = (SpeechAsync *)owner(s);
    CHECK_OUT(out);
    *out = a->id;
    return a->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
}
static HRESULT STDMETHODCALLTYPE speech_info_status(void *s, AsyncStatus *out) {
    SpeechAsync *a = (SpeechAsync *)owner(s);
    CHECK_OUT(out);
    AcquireSRWLockShared(&a->lock);
    *out = a->status;
    HRESULT hr = a->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
    ReleaseSRWLockShared(&a->lock);
    return hr;
}
static HRESULT STDMETHODCALLTYPE speech_info_error(void *s, HRESULT *out) {
    SpeechAsync *a = (SpeechAsync *)owner(s);
    CHECK_OUT(out);
    AcquireSRWLockShared(&a->lock);
    *out = a->status == Error || a->status == Canceled ? a->error : S_OK;
    HRESULT hr = a->closed ? E_ILLEGAL_METHOD_CALL : S_OK;
    ReleaseSRWLockShared(&a->lock);
    return hr;
}
static HRESULT STDMETHODCALLTYPE speech_info_cancel(void *s) {
    SpeechAsync *a = (SpeechAsync *)owner(s);
    if (a->closed)
        return E_ILLEGAL_METHOD_CALL;
    speech_complete(a, Canceled, SPEECH_CANCELED, NULL, FALSE); /* 已結束的作業取消無效果。 */
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE speech_info_close(void *s) {
    SpeechAsync *a = (SpeechAsync *)owner(s);
    AcquireSRWLockExclusive(&a->lock);
    HRESULT hr = a->status == Started ? E_ILLEGAL_STATE_CHANGE : S_OK;
    if (SUCCEEDED(hr))
        a->closed = 1;
    ReleaseSRWLockExclusive(&a->lock);
    return hr;
}
static const SpeechAsyncVtbl speech_async_object_vt = {GENERIC_SLOTS, speech_put_completed, speech_get_completed, speech_results_object};
static const SpeechAsyncVtbl speech_async_boolean_vt = {GENERIC_SLOTS, speech_put_completed, speech_get_completed, speech_results_boolean};
static const SpeechInfoVtbl speech_info_vt = {GENERIC_SLOTS, speech_info_id, speech_info_status, speech_info_error, speech_info_cancel,
                                              speech_info_close};
static SpeechAsync *make_speech_async(const GUID *iid, const SpeechAsyncVtbl *vtable, const WCHAR *name) {
    SpeechAsync *a = make_object(sizeof(SpeechAsync), NULL, 0, name, destroy_speech_async);
    if (!a)
        return NULL;
    a->binding[0] = (Binding){iid, vtable};
    a->binding[1] = (Binding){&iid_async_info, &speech_info_vt};
    rebind(&a->base, a->binding, 2);
    InitializeSRWLock(&a->lock);
    a->status = Started;
    a->id = (UINT32)InterlockedIncrement(&async_ids);
    return a;
}

/* ---- SpeechSynthesisStream：委派給 shcore 的 RandomAccessStreamOverStream，另提供 ContentType 與 Markers ---- */
enum { SS_CONTENT, SS_RANDOM, SS_INPUT, SS_OUTPUT, SS_CLOSABLE, SS_TYPE, SS_SPEECH, SS_VIEWS };
typedef struct SpeechStream SpeechStream;
typedef struct {
    const void *vtable;
    SpeechStream *owner;
} SpeechStreamView;
struct SpeechStream {
    SpeechStreamView view[SS_VIEWS];
    volatile LONG refs;
    IUnknown *marshal;
    void *random, *input, *output, *closable;
};
static const GUID *const speech_stream_iids[SS_VIEWS] = {&iid_ras_content, &iid_ras, &iid_input_stream, &iid_output_stream,
                                                         &iid_closable, &iid_content_type, &iid_speech_stream};
static SpeechStream *ss(void *s) { return ((SpeechStreamView *)s)->owner; }
static ULONG STDMETHODCALLTYPE ss_add(void *s) { return InterlockedIncrement(&ss(s)->refs); }
static ULONG STDMETHODCALLTYPE ss_release(void *s) {
    SpeechStream *t = ss(s);
    ULONG refs = InterlockedDecrement(&t->refs);
    if (!refs) {
        if (t->marshal && t->marshal != (IUnknown *)(uintptr_t)-1)
            IUnknown_Release(t->marshal);
        void *parts[] = {t->random, t->input, t->output, t->closable};
        for (unsigned i = 0; i < ARRAYSIZE(parts); ++i)
            if (parts[i])
                IUnknown_Release((IUnknown *)parts[i]);
        dispose_memory(t);
        InterlockedDecrement(&objects);
    }
    return refs;
}
static HRESULT STDMETHODCALLTYPE ss_query(void *s, REFIID iid, void **out) {
    SpeechStream *t = ss(s);
    CHECK_OUT(out);
    *out = NULL;
    if (!iid)
        return E_INVALIDARG;
    if (equal_iid(iid, &IID_IUnknown) || equal_iid(iid, &iid_inspectable) || equal_iid(iid, &iid_agile))
        *out = &t->view[SS_CONTENT];
    else if (equal_iid(iid, &IID_IMarshal))
        return winrt_query_ftm((IUnknown *)&t->view[SS_CONTENT], &t->marshal, iid, out);
    else
        for (unsigned i = 0; i < SS_VIEWS; ++i)
            if (equal_iid(iid, speech_stream_iids[i])) {
                *out = &t->view[i];
                break;
            }
    if (!*out)
        return E_NOINTERFACE;
    InterlockedIncrement(&t->refs);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE ss_iids(void *s, ULONG *count, IID **out) {
    (void)s;
    if (!count || !out)
        return E_POINTER;
    *count = 0;
    *out = CoTaskMemAlloc(SS_VIEWS * sizeof(IID));
    if (!*out)
        return E_OUTOFMEMORY;
    for (unsigned i = 0; i < SS_VIEWS; ++i)
        (*out)[i] = *speech_stream_iids[i];
    *count = SS_VIEWS;
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE ss_name(void *s, HSTRING *v) {
    (void)s;
    return make_string(L"Windows.Media.SpeechSynthesis.SpeechSynthesisStream", v);
}
#define SS_SLOTS ss_query, ss_add, ss_release, ss_iids, ss_name, generic_trust
#define SS_RANDOM(t) SPEECH_VTBL((t)->random, SpeechRandomVtbl)
static HRESULT STDMETHODCALLTYPE ss_get_size(void *s, UINT64 *v) { return SS_RANDOM(ss(s))->get_Size(ss(s)->random, v); }
static HRESULT STDMETHODCALLTYPE ss_put_size(void *s, UINT64 v) { return SS_RANDOM(ss(s))->put_Size(ss(s)->random, v); }
static HRESULT STDMETHODCALLTYPE ss_input_at(void *s, UINT64 p, void **v) { return SS_RANDOM(ss(s))->GetInputStreamAt(ss(s)->random, p, v); }
static HRESULT STDMETHODCALLTYPE ss_output_at(void *s, UINT64 p, void **v) { return SS_RANDOM(ss(s))->GetOutputStreamAt(ss(s)->random, p, v); }
static HRESULT STDMETHODCALLTYPE ss_position(void *s, UINT64 *v) { return SS_RANDOM(ss(s))->get_Position(ss(s)->random, v); }
static HRESULT STDMETHODCALLTYPE ss_seek(void *s, UINT64 p) { return SS_RANDOM(ss(s))->Seek(ss(s)->random, p); }
static HRESULT STDMETHODCALLTYPE ss_clone(void *s, void **v) { return SS_RANDOM(ss(s))->CloneStream(ss(s)->random, v); }
static HRESULT STDMETHODCALLTYPE ss_can_read(void *s, boolean *v) { return SS_RANDOM(ss(s))->get_CanRead(ss(s)->random, v); }
static HRESULT STDMETHODCALLTYPE ss_can_write(void *s, boolean *v) { return SS_RANDOM(ss(s))->get_CanWrite(ss(s)->random, v); }
static HRESULT STDMETHODCALLTYPE ss_read(void *s, void *buffer, UINT32 count, INT32 options, void **v) {
    return SPEECH_VTBL(ss(s)->input, SpeechInputVtbl)->ReadAsync(ss(s)->input, buffer, count, options, v);
}
static HRESULT STDMETHODCALLTYPE ss_write(void *s, void *buffer, void **v) {
    return SPEECH_VTBL(ss(s)->output, SpeechOutputVtbl)->WriteAsync(ss(s)->output, buffer, v);
}
static HRESULT STDMETHODCALLTYPE ss_flush(void *s, void **v) { return SPEECH_VTBL(ss(s)->output, SpeechOutputVtbl)->FlushAsync(ss(s)->output, v); }
static HRESULT STDMETHODCALLTYPE ss_close(void *s) { return SPEECH_VTBL(ss(s)->closable, SpeechClosableVtbl)->Close(ss(s)->closable); }
static HRESULT STDMETHODCALLTYPE ss_content_type(void *s, HSTRING *v) {
    (void)s;
    return make_string(L"audio/wav", v);
}
static HRESULT STDMETHODCALLTYPE ss_markers(void *s, void **v) {
    (void)s;
    CHECK_OUT(v);
    /* 未要求字詞／句子邊界中繼資料時，Windows 的標記清單同樣為空。 */
    return make_vector(&vt_marker, NULL, 0, v);
}
static const SpeechInspectableVtbl ss_content_vt = {SS_SLOTS};
static const SpeechRandomVtbl ss_random_vt = {SS_SLOTS, ss_get_size, ss_put_size, ss_input_at, ss_output_at, ss_position, ss_seek, ss_clone,
                                               ss_can_read, ss_can_write};
static const SpeechInputVtbl ss_input_vt = {SS_SLOTS, ss_read};
static const SpeechOutputVtbl ss_output_vt = {SS_SLOTS, ss_write, ss_flush};
static const SpeechClosableVtbl ss_closable_vt = {SS_SLOTS, ss_close};
static const SpeechContentVtbl ss_type_vt = {SS_SLOTS, ss_content_type};
static const SpeechMarkersVtbl ss_speech_vt = {SS_SLOTS, ss_markers};
static const void *const speech_stream_vtables[SS_VIEWS] = {&ss_content_vt, &ss_random_vt, &ss_input_vt, &ss_output_vt,
                                                            &ss_closable_vt, &ss_type_vt, &ss_speech_vt};
typedef HRESULT(WINAPI *SpeechOverStream)(IStream *, int, REFIID, void **);
/* 回傳 ISpeechSynthesisStream。WAVE 位元組由記憶體 IStream 複製保存。 */
static HRESULT make_speech_stream(const BYTE *data, UINT32 size, IUnknown **out) {
    *out = NULL;
    static SpeechOverStream over_stream;
    if (!over_stream) {
        HMODULE shcore = LoadLibraryW(L"shcore.dll");
        over_stream = shcore ? (SpeechOverStream)(void *)GetProcAddress(shcore, "CreateRandomAccessStreamOverStream") : NULL;
        if (!over_stream)
            return E_NOINTERFACE;
    }
    IStream *memory = SHCreateMemStream(data, size);
    if (!memory)
        return E_OUTOFMEMORY;
    IUnknown *random = NULL;
    HRESULT hr = over_stream(memory, 0 /* BSOS_DEFAULT */, &iid_ras, (void **)&random);
    IStream_Release(memory);
    if (FAILED(hr))
        return hr;
    SpeechStream *t = alloc_zero(sizeof(SpeechStream));
    if (!t) {
        IUnknown_Release(random);
        return E_OUTOFMEMORY;
    }
    t->refs = 1;
    t->marshal = (IUnknown *)(uintptr_t)-1;
    t->random = random;
    for (unsigned i = 0; i < SS_VIEWS; ++i)
        t->view[i] = (SpeechStreamView){speech_stream_vtables[i], t};
    InterlockedIncrement(&objects);
    if (FAILED(hr = IUnknown_QueryInterface(random, &iid_input_stream, &t->input)) ||
        FAILED(hr = IUnknown_QueryInterface(random, &iid_output_stream, &t->output)) ||
        FAILED(hr = IUnknown_QueryInterface(random, &iid_closable, &t->closable))) {
        ss_release(&t->view[SS_CONTENT]);
        return hr;
    }
    *out = (IUnknown *)&t->view[SS_SPEECH];
    return S_OK;
}

/* ---- 合成作業：宿主執行緒合成，客體背景執行緒輪詢完成 ---- */
static DWORD WINAPI speech_worker(void *parameter) {
    SpeechAsync *a = parameter;
    UINT32 bytes = 0;
    HRESULT hr;
    for (;;) {
        hr = SpeechStatus(a->job, &bytes);
        if (hr != S_FALSE)
            break;
        AcquireSRWLockShared(&a->lock);
        BOOL canceled = a->status != Started;
        ReleaseSRWLockShared(&a->lock);
        if (canceled)
            break;
        Sleep(10);
    }
    BYTE *data = SUCCEEDED(hr) && hr != S_FALSE ? HeapAlloc(GetProcessHeap(), 0, bytes ? bytes : 1) : NULL;
    UINT32 copied = 0;
    if (data)
        while (copied < bytes) {
            UINT32 n = SpeechRead(a->job, copied, data + copied, bytes - copied);
            if (!n)
                break;
            copied += n;
        }
    SpeechEnd(a->job);
    if (hr == S_FALSE) {
        /* 已取消：宿主合成完成後自行回收。 */
    } else if (FAILED(hr)) {
        speech_complete(a, Error, hr, NULL, FALSE);
    } else if (!data || copied != bytes) {
        speech_complete(a, Error, data ? E_FAIL : E_OUTOFMEMORY, NULL, FALSE);
    } else {
        IUnknown *stream = NULL;
        hr = make_speech_stream(data, bytes, &stream);
        speech_complete(a, SUCCEEDED(hr) ? Completed : Error, hr, stream, FALSE);
    }
    if (data)
        HeapFree(GetProcessHeap(), 0, data);
    drop(&a->base);
    return 0;
}

/* ---- SpeechSynthesizerOptions ---- */
typedef struct {
    Object base;
    SRWLOCK lock;
    boolean word, sentence;
    DOUBLE volume, rate, pitch;
    INT32 appended, punctuation;
} SpeechOptions;
static SpeechOptions *options_of(void *s) { return (SpeechOptions *)owner(s); }
#define SPEECH_OPTION_GET(fn, field, T)                                                                                \
    static HRESULT STDMETHODCALLTYPE fn(void *s, T *v) {                                                               \
        CHECK_OUT(v);                                                                                                  \
        SpeechOptions *o = options_of(s);                                                                              \
        AcquireSRWLockShared(&o->lock);                                                                                \
        *v = o->field;                                                                                                 \
        ReleaseSRWLockShared(&o->lock);                                                                                \
        return S_OK;                                                                                                   \
    }
#define SPEECH_OPTION_PUT(fn, field, T, valid)                                                                         \
    static HRESULT STDMETHODCALLTYPE fn(void *s, T v) {                                                                \
        if (!(valid))                                                                                                  \
            return E_INVALIDARG;                                                                                       \
        SpeechOptions *o = options_of(s);                                                                              \
        AcquireSRWLockExclusive(&o->lock);                                                                             \
        o->field = v;                                                                                                  \
        ReleaseSRWLockExclusive(&o->lock);                                                                             \
        return S_OK;                                                                                                   \
    }
SPEECH_OPTION_GET(options_get_word, word, boolean)
SPEECH_OPTION_PUT(options_put_word, word, boolean, TRUE)
SPEECH_OPTION_GET(options_get_sentence, sentence, boolean)
SPEECH_OPTION_PUT(options_put_sentence, sentence, boolean, TRUE)
SPEECH_OPTION_GET(options_get_volume, volume, DOUBLE)
SPEECH_OPTION_PUT(options_put_volume, volume, DOUBLE, v >= 0.0 && v <= 1.0)
SPEECH_OPTION_GET(options_get_rate, rate, DOUBLE)
SPEECH_OPTION_PUT(options_put_rate, rate, DOUBLE, v >= 0.5 && v <= 6.0)
SPEECH_OPTION_GET(options_get_pitch, pitch, DOUBLE)
SPEECH_OPTION_PUT(options_put_pitch, pitch, DOUBLE, v >= 0.0 && v <= 2.0)
SPEECH_OPTION_GET(options_get_appended, appended, INT32)
SPEECH_OPTION_PUT(options_put_appended, appended, INT32, v == 0 || v == 1)
SPEECH_OPTION_GET(options_get_punctuation, punctuation, INT32)
SPEECH_OPTION_PUT(options_put_punctuation, punctuation, INT32, v == 0 || v == 1)
static const SpeechOptionsVtbl speech_options_vt = {GENERIC_SLOTS, options_get_word, options_put_word, options_get_sentence,
                                                    options_put_sentence};
static const SpeechOptions2Vtbl speech_options2_vt = {GENERIC_SLOTS, options_get_volume, options_put_volume, options_get_rate,
                                                      options_put_rate, options_get_pitch, options_put_pitch};
static const SpeechOptions3Vtbl speech_options3_vt = {GENERIC_SLOTS, options_get_appended, options_put_appended,
                                                      options_get_punctuation, options_put_punctuation};
static const Binding speech_options_bindings[] = {
    {&iid_speech_options, &speech_options_vt}, {&iid_speech_options2, &speech_options2_vt}, {&iid_speech_options3, &speech_options3_vt}};

/* ---- SpeechSynthesizer ---- */
typedef struct {
    Object base;
    SRWLOCK lock;
    UINT32 voice;
    SpeechOptions *options;
    LONG closed;
} SpeechSynth;
static void destroy_speech_synth(Object *o) {
    SpeechSynth *t = (SpeechSynth *)o;
    if (t->options)
        drop(&t->options->base);
}
static SpeechSynth *synth_of(void *s) { return (SpeechSynth *)owner(s); }
static HRESULT speech_synthesize(void *s, HSTRING text, BOOL ssml, void **out) {
    SpeechSynth *t = synth_of(s);
    CHECK_OUT(out);
    *out = NULL;
    if (InterlockedCompareExchange(&t->closed, 0, 0))
        return RO_E_CLOSED;
    SpeechAsync *a = make_speech_async(&ao_speech_stream, &speech_async_object_vt,
                                       L"Windows.Foundation.IAsyncOperation`1<Windows.Media.SpeechSynthesis.SpeechSynthesisStream>");
    if (!a)
        return E_OUTOFMEMORY;
    UINT32 length = 0;
    const WCHAR *raw = WindowsGetStringRawBuffer(text, &length);
    AcquireSRWLockShared(&t->lock);
    UINT32 voice = t->voice;
    ReleaseSRWLockShared(&t->lock);
    SpeechOptions *o = t->options;
    AcquireSRWLockShared(&o->lock);
    UINT32 volume = (UINT32)(o->volume * 1000.0 + 0.5), rate = (UINT32)(o->rate * 1000.0 + 0.5), pitch = (UINT32)(o->pitch * 1000.0 + 0.5);
    ReleaseSRWLockShared(&o->lock);
    a->job = SpeechBegin(raw, length, voice < speech_voice_count ? speech_voices[voice].host : NULL, ssml ? 1 : 0, volume, rate, pitch);
    if (!a->job) {
        DWORD error = GetLastError();
        speech_complete(a, Error, error ? HRESULT_FROM_WIN32(error) : E_FAIL, NULL, FALSE);
    } else {
        retain(&a->base); /* 背景執行緒持有一份引用。 */
        HANDLE worker = CreateThread(NULL, 0, speech_worker, a, 0, NULL);
        if (worker)
            CloseHandle(worker);
        else {
            DWORD error = GetLastError();
            SpeechEnd(a->job);
            drop(&a->base);
            speech_complete(a, Error, HRESULT_FROM_WIN32(error ? error : ERROR_NOT_ENOUGH_MEMORY), NULL, FALSE);
        }
    }
    return publish(&a->base, &ao_speech_stream, out);
}
static HRESULT STDMETHODCALLTYPE synth_text(void *s, HSTRING text, void **out) { return speech_synthesize(s, text, FALSE, out); }
static HRESULT STDMETHODCALLTYPE synth_ssml(void *s, HSTRING text, void **out) { return speech_synthesize(s, text, TRUE, out); }
static HRESULT STDMETHODCALLTYPE synth_put_voice(void *s, void *voice) {
    SpeechSynth *t = synth_of(s);
    UINT32 index = speech_voice_index(voice);
    if (index >= speech_voice_count)
        return E_INVALIDARG;
    AcquireSRWLockExclusive(&t->lock);
    t->voice = index;
    ReleaseSRWLockExclusive(&t->lock);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE synth_get_voice(void *s, void **out) {
    SpeechSynth *t = synth_of(s);
    CHECK_OUT(out);
    *out = NULL;
    AcquireSRWLockShared(&t->lock);
    UINT32 index = t->voice;
    ReleaseSRWLockShared(&t->lock);
    return index < speech_voice_count ? make_speech_voice(index, out) : S_OK;
}
static HRESULT STDMETHODCALLTYPE synth_options(void *s, void **out) {
    CHECK_OUT(out);
    return query(&synth_of(s)->options->base, &iid_speech_options, out);
}
static HRESULT STDMETHODCALLTYPE synth_close(void *s) {
    InterlockedExchange(&synth_of(s)->closed, 1);
    return S_OK;
}
static const SpeechSynthVtbl speech_synth_vt = {GENERIC_SLOTS, synth_text, synth_ssml, synth_put_voice, synth_get_voice};
static const SpeechSynth2Vtbl speech_synth2_vt = {GENERIC_SLOTS, synth_options};
static const SpeechClosableVtbl speech_synth_close_vt = {GENERIC_SLOTS, synth_close};
static const Binding speech_synth_bindings[] = {
    {&iid_speech_synth, &speech_synth_vt}, {&iid_speech_synth2, &speech_synth2_vt}, {&iid_closable, &speech_synth_close_vt}};

/* ---- 啟用工廠：IActivationFactory、IInstalledVoicesStatic、IInstalledVoicesStatic2 ---- */
static HRESULT STDMETHODCALLTYPE speech_activate(IActivationFactory *s, IInspectable **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    SpeechSynth *t = make_object(sizeof(SpeechSynth), speech_synth_bindings, ARRAYSIZE(speech_synth_bindings),
                                 L"Windows.Media.SpeechSynthesis.SpeechSynthesizer", destroy_speech_synth);
    if (!t)
        return E_OUTOFMEMORY;
    InitializeSRWLock(&t->lock);
    t->voice = speech_default_index();
    t->options = make_object(sizeof(SpeechOptions), speech_options_bindings, ARRAYSIZE(speech_options_bindings),
                             L"Windows.Media.SpeechSynthesis.SpeechSynthesizerOptions", NULL);
    if (!t->options) {
        drop(&t->base);
        return E_OUTOFMEMORY;
    }
    InitializeSRWLock(&t->options->lock);
    t->options->volume = t->options->rate = t->options->pitch = 1.0;
    return publish(&t->base, &iid_inspectable, (void **)out);
}
static HRESULT STDMETHODCALLTYPE speech_all_voices(void *s, void **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    ensure_speech_voices();
    void **items = speech_voice_count ? alloc_zero(speech_voice_count * sizeof(void *)) : NULL;
    if (speech_voice_count && !items)
        return E_OUTOFMEMORY;
    for (UINT32 i = 0; i < speech_voice_count; ++i) {
        HRESULT hr = make_speech_voice(i, &items[i]);
        if (FAILED(hr)) {
            while (i) {
                IUnknown *item = items[--i];
                IUnknown_Release(item);
            }
            dispose_memory(items);
            return hr;
        }
    }
    return make_vector(&vt_voice, items, speech_voice_count, out);
}
static HRESULT STDMETHODCALLTYPE speech_default_voice(void *s, void **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    UINT32 index = speech_default_index();
    return index < speech_voice_count ? make_speech_voice(index, out) : S_OK;
}
/* 預設語音寫入 Speech_OneCore 的 DefaultTokenId（沙箱登錄）。 */
static HRESULT STDMETHODCALLTYPE speech_try_default(void *s, void *voice, void **out) {
    (void)s;
    CHECK_OUT(out);
    *out = NULL;
    if (!voice)
        return E_INVALIDARG;
    ensure_speech_voices();
    UINT32 index = speech_voice_index(voice);
    SpeechAsync *a = make_speech_async(&ao_boolean, &speech_async_boolean_vt, L"Windows.Foundation.IAsyncOperation`1<Boolean>");
    if (!a)
        return E_OUTOFMEMORY;
    boolean stored = FALSE;
    if (index < speech_voice_count) {
        const WCHAR *id = speech_voices[index].id;
        stored = RegSetKeyValueW(HKEY_CURRENT_USER, speech_default_key, L"DefaultTokenId", REG_SZ, id,
                                 (DWORD)((lstrlenW(id) + 1) * sizeof(WCHAR))) == ERROR_SUCCESS;
    }
    speech_complete(a, Completed, S_OK, NULL, stored);
    return publish(&a->base, &ao_boolean, out);
}
static const IActivationFactoryVtbl speech_factory_vt = {INSPECT_SLOTS(activation), speech_activate};
static const SpeechInstalledVtbl speech_installed_vt = {GENERIC_SLOTS, speech_all_voices, speech_default_voice};
static const SpeechInstalled2Vtbl speech_installed2_vt = {GENERIC_SLOTS, speech_try_default};
static const Binding speech_factory_bindings[] = {
    {&iid_activation, &speech_factory_vt}, {&iid_installed_voices, &speech_installed_vt}, {&iid_installed_voices2, &speech_installed2_vt}};
