# GTA V düşük FPS: VEXA/FEX kaynak incelemesi

15 Kasım 2026. İnceleme telefon bağlantısı, ADB, oyun açma, kurulum veya yeni cihaz ölçümü kullanmadan yapıldı. Kullanıcının istediği GPT 6.1 Sol / medium ajanları on ayrı alanı inceledi; aynı anda en fazla üç alt ajan çalıştırıldı. Ana ajan bulguları karşılaştırdı, önemli kod yollarını yeniden okudu ve ikili dosya kanıtını bağımsız doğruladı.

## Sonuç

**Kodda giderilebilir somut sorunlar var. Kalan 18–30 FPS'nin tek baskın nedenini mevcut çevrimdışı kanıtla belirlemek mümkün olmadı.** Özellikle üç farklı sonuç birbirine karıştırılmamalı:

- Sürekli kare maliyeti: BC dokularının sıkıştırmasız bellekte tutulması, çizim/çeviri işi, ek sunum kopyaları ve beklemeleri, optimizasyonsuz VEXA köprüsü.
- Aralıklı takılmalar: yeni pipeline oluşturma, BC çözme/yükleme, önbelleğin çağrıyı bekleterek kaydedilmesi, FEX invalidation/JIT çalışma kümesi değişimleri.
- Tanılamayı engelleyen eksikler: JIT sembol tamponunun yanlış zaman hesabı, X11 sunumunda bazı ölçüm/hint yollarının atlanması, tüm kareyi kapsamayan GPU zamanlaması.

En güçlü **genel mimari aday**, BC desteği olmayan Mali'de dokuları açıp daha büyük görüntüler olarak tutmamızın, aynı grafik kuyruğunda çözme/kopyalama ve Android sunumuyla birleşmesi. En net **bizim uygulamamızda düzeltilebilir bulgular**, VEXA yerel köprüsünün O0 derlenmesi ve shader önbelleğinin çok süreçli yayınlama/kayıt politikası. Bu sıralama bir ölçülmüş FPS katkısı sıralaması değildir.

## Kullanılan gerçek çalışma bağlamı

- GTA V Legacy, 64 bit, GE-Proton10-34, çalışan ESYNC, 1280×720 pencere modu ve düşük grafik ayarları.
- Önceki aynı kapı kompozisyonunda Proton11 gözlemleri 2,8–4,1 FPS; GE10-34/ESYNC gözlemi 18,9 FPS. Sonraki farklı/panoramik görüntüler yaklaşık 5–31 FPS aralığında. Bunlar HUD anlık okumalarıdır; ortalama, yüzde birlik düşük FPS veya tam aynı sahne A/B değildir. Wine sürümü de değiştiğinden kazancın tamamı yalnız ESYNC'e atanamaz.
- 954 örnekli eski CPU profili yaklaşık %79 isimsiz JIT/yürütülebilir bölge gösterir. Bu oran FEX'in boşa harcadığı süre değildir; çevrilmiş GTA, Wine, DXVK ve destek kodu birlikte bulunabilir. Mali sürücüsünün CPU payı GPU çalışma süresi değildir.
- Kullanıcı Home'a çıktıktan sonraki düşük saat hızları, LOW_MEMORY ve SwapPss kayıtları ön plandaki FPS nedenini göstermez. Yetim süreç sorunu önceki görevde düzeltilmiş ve worker öldürme testiyle doğrulanmıştır; bu rapor onu yeniden açık sorun saymaz.
- VEXA HEAD `aece2f2b45d31451a157cdaa9269bf4ed3477d4e`, FEX HEAD `a680ea977ddf6021df78c173175fda244a016bf1`, aktif DXVK HEAD `c3dd74be6baec53786d4e064a572185b70347a17`. Üç çalışma ağacında da önceki değişiklikler var; yalnız commit kimliği denetlenen tüm kaynakları tanımlamaz.

## Öncelikli bulgular

### 1. VEXA'nın yerel sunum köprüsü O0 derlenmiş

**Doğrulandı; FPS etkisinin büyüklüğü ölçülmedi.** FEX çekirdeği ve Vulkan host thunk'ı O2/ThinLTO, DXVK O3. Ancak VEXA'nın kendi `vulkan_wsi.cpp`, `x11_present.cpp` ve diğer yerel kaynakları debug APK'da optimizasyon seçeneği olmadan derlenmiş. Optimize edilmiş FEX arşivlerini bağlamak bu kaynakları optimize etmiyor.

Kaynak/derleme zinciri: `app/build.gradle.kts:394`, `app/src/main/cpp/CMakeLists.txt:32`, `app/.cxx/Debug/5k4l3x2g/arm64-v8a/build.ninja:204`. Son kurulmuş APK'nın kayıtlı SHA256'sı yerel dosyayla eşleşiyor. ZIP içindeki `.text`, yerel bağlanmış kütüphanenin koduyla bağımsız ham ELF okumasında eşleşti.

Ayrı çıktı klasöründe yalnız iki kaynak dosyası O2 ile derlendi:

| Kaynak | O0 yürütülebilir `.text*` | O2 yürütülebilir `.text*` |
|---|---:|---:|
| x11_present.cpp | 113.264 bayt | 40.492 bayt |
| vulkan_wsi.cpp | 265.372 bayt | 68.776 bayt |

Bu kod üretimi farkıdır; çalışma süresi veya FPS kazancı değildir. İlk düşük riskli uygulama adımı, debug sembollerini koruyarak bu yerel hedefleri optimize etmek ve aynı APK/runtime şartlarında karşılaştırmaktır. Tüm APK'yı başka yayın moduna geçirmek veya FEX doğruluk seçeneklerini kapatmak gerekmez. Ayrıntı: **10-build-observability.md**.

### 2. Shader önbelleği farklı süreçlerin katkısını kaybedebilir

**Dosya yayınlama algoritmasındaki sorun doğrulandı; GTA'da hangi sıklıkta olduğu ölçülmedi.** Fossilize'ın özel `Device::initDiskCache/saveDiskCache` kodu her cihaz için aynı oyun dizinindeki `driver.bin` dosyasını kullanıyor. Kilit VkDevice başına; dosya bütün süreç/cihazlar arasında ortak.

- İki süreç aynı başlangıç dosyasını okuyup farklı pipeline'lar eklerse son yazan diğerinin yeni katkısını silebilir. Atomik rename bu kaybı önlemez.
- Aynı PID'de iki VkDevice aynı `driver.bin.tmp.<PID>` adına yazar; geçici dosyada da çakışma mümkündür.
- Daha geç kapanan launcher/CEF cihazının eski görüntüsü daha zengin oyun önbelleğinin yerine geçebilir. Bu olasılığın gerçek GTA kaydında gerçekleştiği gösterilmedi.

Kaynak: `third_party/Fossilize/layer/device.cpp:104`, `:130`, `:140`; `device.hpp:38`. Bayt temsilleriyle çevrimdışı dosya yayını deneyi son-yazan kaybını ve ortak geçici ad çakışmasını yeniden üretti; Vulkan içerik testi değildir.

Güvenli yön: cihaz başına benzersiz geçici dosya; uyumlu güncel cache'i birleştiren koordineli yayınlama veya süreç/cihaz başına ayrı parçalar. Opaque Vulkan cache dosyaları bayt olarak birleştirilemez. Ayrıntı: **06-shader-cache.md**.

### 3. Önbellek kaydı pipeline çağrısını bekletiyor

**Senkron yol doğrulandı; geçmiş Tomb Raider kaydında kayıt başına 32,348 ms görüldü. Bu GTA ölçümü değildir.** İlk pipeline çağrısı, her 128'inci çağrı veya son kayıttan beş saniye sonraki ilk oluşturma çağrısı tüm cache'i dışarı alıp dosyaya yazabiliyor. Per-device kilit pipeline oluşturma/birleştirme ve bu işlem boyunca tutuluyor.

Tomb Raider'ın 401 çağrılık kaydı yüksek sürekli kilit çekişmesini desteklemiyor: en yüksek kilit beklemesi 0,002 ms. Dolayısıyla kilidi silmek doğru çözüm çıkarımı değildir. Önce değişiklik nesliyle kayıtları birleştirmek, dosya IO'sunu sınırlı arka plan işi yapmak ve gerekli Vulkan cache kilitlemesini korumak gerekir.

Ek eksikler: değişmeyen kayıtlar her açılışta tekrar oynatılıyor; aktif kaydedici ile arşiv sıkıştırma/silme arasında ortak protokol yok; özellik kimliği başına 255 kayıt parçası dolarsa yeni yazma kapanabiliyor. Bunlar sırasıyla başlangıç süresi ve koşullu kalıcılık sorunlarıdır. Ayrıntı: **06-shader-cache.md**.

### 4. BC dokuları bellekte 2–8 kat daha büyük biçime dönüşüyor

**Aktif uygulama ve format matematiği doğrulandı.** Eski GTA sürücü kaydı BC desteğini kapalı gösteriyor. Özelleştirilmiş DXVK BC1'i RGBA8'e açıyor: blok içi piksel yükü 8 kat. BC3/BC7 için 4 kat, BC4/BC5 için 2 kat, BC6H için 8 kat. Bunlar hizalama, mip kenarları ve sürücü sıkıştırması hariç format yükü oranları; gerçek RAM ölçümü değildir.

GPU decoder gerçekten aynı hash'li kullanılan DXVK DLL'inde var. Ancak GPU ile çözmek sıkıştırılmış dokuyu tekrar sıkıştırılmış tutmuyor. Her alt-kaynak yüklemesinde sıkıştırılmış scratch buffer + açılmış scratch image oluşturulabiliyor; copy → compute decode → final image copy yapılıyor. Bu yol render pass'i kapatıp durumu geçersiz kılabiliyor ve ExecBuffer üzerinde çalışıyor. Decoder pipeline'ı ise önbellekli; her dokuda yeniden oluşturulmuyor.

Kaynak: `../dxvk/src/dxgi/dxgi_format.cpp:874`, `d3d11/d3d11_texture.cpp:22`, `dxvk/dxvk_context.cpp:3709`, `:3816`, `:3861`, `:3936`, `:3950`.

Öncelik: format/byte/yol sayacı, sonra tamamlanma çitlerine uyan sınırlı scratch havuzu, mip yüklemelerini toplama ve uygun görüntüye doğrudan çözme. Sıkıştırmasız kalıcı yük ayrı bir mimari maliyettir. Logdaki genel "CPU decoding" satırı hangi dokunun hangi yoldan geçtiğini göstermiyor. Ayrıntı: **05-dxvk.md**.

### 5. Mobil birleşik belleğe uygun bütçe bilgisi eksik

**Kod yolu doğrulandı; ön planda bellek baskısı nedeni henüz gösterilmedi.** Eski GTA logunda `extMemoryBudget=0`. Bu durumda DXVK tam Vulkan heap büyüklüğünü bütçe kabul ediyor ve DXGI kullanımını kendi kullanım sayacıyla bildiriyor. Android, Wine/FEX ve diğer süreçlerin toplam ihtiyacı burada yer almıyor. En büyük 10,89 GiB DEVICE_LOCAL heap'in oyuna dedicated memory diye verilmesi fiziksel ayrı VRAM olduğu anlamına gelmiyor.

`updateMemoryHeapBudgets()` extension yoksa `dxvk.maxMemoryBudget` okunmadan dönüyor (`../dxvk/src/dxvk/dxvk_memory.cpp:2257`). Pozitif debug sınırı verilse bile bu yolda uygulanmıyor. Mevcut GTA kaydında böyle bir pozitif sınır verildiğine kanıt yok; varsayılan sıfır. Bu seçenek upstream açıklamasında debug amaçlı ve performansı kötüleştirebilir.

UMA'da discrete-GPU eviction yolu özellikle kapalıdır; bu nedenle sadece bir bütçe sayısı eklemek canlı kaynakları güvenle boşaltan bir sistem oluşturmaz. Boş chunk temizleme ve referans bırakma zaten mevcut. Bu bir kanıtlanmış sonsuz bellek kaçağı değildir. Ayrıntı: **07-memory.md**.

### 6. X11/Android sunumu ek işler içeriyor; sabit 30 FPS sınırı bulunmadı

**Ek işlerin koşulları doğrulandı; GTA kare maliyeti ölçülmedi.** Mevcut WSI FIFO destekliyor; işçi GPU tamamlanmasını bekleyip X11'e asenkron sunuyor. Eski GTA logunda üç görüntü var. Sonsuz ana-thread beklemesi veya her kare zorunlu X11 roundtrip bulunmadı.

AHB biçimi koşulunda BGRA→RGBA blit, gerçekten sRGB swapchain olduğunda ilave ham kopya, flip şartları sağlanmazsa GLES pixmap/root kopyası var. Termux renderer ortak root kilidi altında EGL fence bekliyor ve swap sonrasında ayrıca küçük hazırlık işi/fence yapıyor. Bunlar kaynakta gerçek maliyetler; her biri her kare aynı koşulda oluşmuyor.

Pencere modu tek başına copy yolunu kanıtlamaz; tam root boyutlu çerçevesiz pencere flip şartlarını sağlayabilir. FIFO tek başına 30 FPS demek değildir. Termux'un başlangıçtaki 30 değeri de çalışan 33 ms timer kanıtı değil; gerçek redraw Choreographer ile ilerliyor. Paketlenen Xlorie hazır ikili: yalnız VEXA derlemek Termux kaynak değişikliklerini pakete taşımaz. Ayrıntı: **04-wsi.md**.

### 7. FEX tarafında araştırılacak somut CPU yolları var

L2'nin kapalı olduğu varsayılan politikada L1 kaçırmaları C++/L3 kilitli aramaya gidebiliyor. SMC takibi mmap/mprotect değişimlerinde tüm thread'lere invalidation işi yayıyor; kod olmayan aralıklarda da giriş maliyeti oluşabiliyor. JIT buffer nesilleri 16→32→64→128 MiB büyüyor; eski GTA map'inde bu nesillere uyan bölgeler var.

Bunlar **ölçülmüş ana neden değil**. `CompileBlock` örnekleri her seferinde yeni çeviri yapıldığını göstermez; mevcut blok araması da bu fonksiyonda. Buffer nesilleri tekrar eden cache taşmasını veya kaçağı tek başına göstermez. L2/multiblock/disk-cache denemeleri ayrı, doğruluk koruyan deneyler olmalı. SMC/TSO/split-lock mekanizmalarını kapatma önerilmiyor. Ayrıntı: **01-fex-jit.md**, **02-sync.md**.

### 8. Ölçüm ve performans hint yolları GTA'yı tam kapsamıyor

Gerçek X11 present `Host.cpp:371` üzerinden erken dönerek ADPF ve alttaki normal present zamanlamasını atlıyor. Mevcut ADPF ayrıca Unity thread adlarını seçiyor, sabit yaklaşık 144 Hz hedefliyor ve present aralığını çalışma süresi diye bildiriyor. Sadece çağrıyı yukarı taşımak iyi bir GTA denetleyicisi sağlamaz.

FEX `JitSymbols.cpp:138` içindeki `LastWrite - Now` karşılaştırması ters. Boyut eşiğine ulaşmayan sembol tamponu amaçlanan 100 ms dolduğunda flush olmuyor. Bu bir FPS nedeni değil, nedeni bulmamızı zorlaştıran tanılama hatasıdır. Mevcut WSI GPU timestamp ölçümü yalnız release/transport kısmını kapsıyor; tüm oyun GPU karesini ölçmüyor. Ayrıntı: **08-scheduling.md**, **10-build-observability.md**.

### 9. Dosya açılışında gereksiz iş ve koşullu doğruluk sorunları

`libvexa_netaddr.c:87` her `fopen/fopen64` çağrısında `dlsym` yapıyor; yalnız route dosyasıyla ilgilenen fallback kontrolü bundan sonra geliyor. Bu preload eski GTA map'inde yüklü, fakat Wine'ın bütün oyun dosyalarını stdio ile açtığı söylenemez. Bir kere güvenli çözümleme yapılması incelenebilir.

FEX `AndroidRootFSOpen.h:154` dizin cache'ini 256 girişle sınırlar. Dolu olduğunda yeni dizini eklemek için önce yürür, ekleyemeyince tam yolu tekrar yürür (`:216`, `:237`, `:112`). Bu tekrarlı iş kaynakta doğrulandı; GTA'da cache doluluğu bilinmiyor. Olağan göreli asset yolları için mevcut hızlı yol korunmalı. Ses köprüsünün queue muhasebesi çevrilmiş kodda, playback OpenAL native tarafta; eldeki kayıt sesin baskın FPS maliyeti olduğunu desteklemiyor. Ayrıntı: **09-io-audio.md**.

Ayrıca Vulkan'da tek pipeline içinde inline shader ve normal modül karışınca tüm aşamaları materialize etmeye çalışan koşullu doğruluk kusuru; tanılama kapalıyken çalışan allocation-counter atomikleri; sysfs MIDR okumaları tamamen başarısızsa kaçabilecek bir CPU erratum kontrolü bulundu. Bunlar rapor 03 ve 01'de tetik koşullarıyla açıklanır. GTA'nın bunları tetiklediği veya FPS kaybının bunlardan geldiği kanıtlanmadı.

## İnceleme alanları ve raporlar

| # | Alan | Rapor |
|---|---|---|
| 1 | FEX JIT, codegen, CPU özellikleri, SMC/TSO, cache | [01-fex-jit.md](01-fex-jit.md) |
| 2 | ESYNC, syscall, futex/eventfd, shared memory | [02-sync.md](02-sync.md) |
| 3 | Vulkan 64/32 bit thunk, marshal, descriptor, feature geçişi | [03-vulkan-bridge.md](03-vulkan-bridge.md) |
| 4 | X11 WSI, Termux compositor, sunum ve renk kopyaları | [04-wsi.md](04-wsi.md) |
| 5 | DXVK, BC, shader/pipeline, AA/SSAO/gölge yolları | [05-dxvk.md](05-dxvk.md) |
| 6 | Fossilize, disk cache, replay, eşzamanlı kayıt | [06-shader-cache.md](06-shader-cache.md) |
| 7 | Bellek bütçesi, allocator, kaynak ömrü ve bellek baskısı | [07-memory.md](07-memory.md) |
| 8 | Android scheduling, ADPF, lifecycle, refresh/topoloji | [08-scheduling.md](08-scheduling.md) |
| 9 | Dosya IO, yol çevirisi, ağ yardımcıları, ses/medya | [09-io-audio.md](09-io-audio.md) |
| 10 | Derleme optimizasyonu, ikili kimlik, log/ölçüm etkileri | [10-build-observability.md](10-build-observability.md) |

## Elenen veya kanıtı olmayan açıklamalar

- GTA'nın 64 bit yoluna 32 bit descriptor/pNext dönüşüm kilitleri mal edilemez. Olağan 64 bit draw/descriptor yolu için koşulsuz büyük kopyalama bulunmadı.
- ESYNC'in olağan amd64 read/write/futex/ppoll yollarında her beklemede dosya adı çevirisi bulunmadı. Çalışan ESYNC, ortam değişkeninin yanında gerçek log/fd kanıtıyla doğrulanmış eski sonuçtur.
- Fossilize GPL sağlamaz; sürücünün olmayan yeteneğini açık ilan etmek çözüm değildir. GPL yokluğunda ilk kullanım pipeline oluşturması senkron olabilir; her draw yeniden compile anlamına gelmez.
- SSAO ve AA'nın kaydedilmiş GTA ayarları kapalı. Kodu okuyarak oyunun kapalı ayarlarının yine de pahalı yanlış hesaplandığı veya gölgelerin ana neden olduğu söylenemez; GPU pass ölçümü yok.
- Main/runtime/xserver için önem binding'leri ve foreground service yolu mevcut. GTA'nın yanlış CPU çekirdeğine atandığı veya termal kısıtla yavaşladığı çevrimdışı kanıtlanmadı.
- Düşük FPS ile kare başına bellek kaçağı eşdeğer değil. Sanal adres rezervasyonu, PSS ve SwapPss farklı ölçülerdir.

## Önerilen uygulama sırası

1. **Ölçümü güvenilir kıl:** JIT sembol flush hatası, gerçek X11 yolunda ölçüm kapsamı; toplu sayaçlar ile pipeline/decode/cache ve sunum aşamalarını ayır. Teşhis çıktıları varsayılan oyunu yavaşlatmasın.
2. **VEXA native debug hedeflerini optimize et:** sembolleri koru; protokol/kaynak ömrü kontrollerini çalıştır; FEX doğruluk bayraklarını değiştirme.
3. **Shader kalıcılığını düzelt:** süreç/cihaz çakışması, eski snapshot'ın yenisini ezmesi, çağrı içi dosya yazımı ve güvenli kapalı-arşiv birleştirme. Cache korunurken ayrı karşılaştır.
4. **BC aktarım işini azalt:** önce yol/byte sayımı; sınırlı scratch tekrar kullanımı ve uygun doğrudan decode. GPU tamamlanmadan kaynak bırakma veya bariyer silme yapma.
5. **Mobil bellek bütçesi tasarla:** Android toplam baş boşluğu, gerçek kaynak muhasebesi, no-extension davranışı ve oyunla paylaşılan bellek reklamını ayrı ele al. Keyfi sert limit ekleme.
6. **Sunum zincirini kısalt:** kullanılan copy/flip yolunu belirle, renk/gamma doğruluğunu koru, root kilidi ve fence'ler için güvenli asenkron sözleşme tasarla. Gerekirse Xlorie'yi gerçekten yeniden üret.
7. **FEX seçeneklerini ancak ayrı deneyle değiştir:** L1/L2, invalidation ve JIT yeniden çalışma sayısı önce sayılmalı; aynı anda pek çok bayrak değiştirmek nedeni gizler.

Bu görevde performans yaması uygulanmadı ve FPS kazancı iddia edilmiyor. Çevrimdışı inceleme tamamlandığında ortaya çıkan iş listesi, bir sonraki uygulama için somut ve kaynak satırlarına dayalıdır. Telefon gerekmeden derleme/cache/doğruluk kusurları düzeltilebilir; kalan darboğazların milisaniye payı ise aynı ön plan sahnesinde CPU/GPU/sunum zaman çizelgesi gerektirir.

## Denetim izi

On alt rapor kod satırlarını, çalıştırılma koşullarını, karşı kanıtları ve güvenli doğrulama yollarını içerir. `audit-manifest.json` repo/model kapsamını kaydeder. O2 nesneleri, komutlar, kaynak hash'leri, ELF karşılaştırmaları `build/performance-audit-2026-11-15/` içindedir.

İkili incelemede bir ajanın `llvm-objcopy --dump-section` komutu çıktı dosyası vermediği için bağlı ara kütüphaneyi yeniden yazdı. APK/kaynaklar değişmedi. Ana ajan ham ELF bölüm okumasıyla kod eşitliğini bağımsız doğruladı ve ara kütüphaneyi değişmemiş merged-native kopyasından, APK üyesiyle birebir eşleşen baytlara geri yükledi. Olay `inspection-restoration.json` ve rapor 10'da açıklanmıştır; yeni APK derlenmedi/kurulmadı.
