# Doku ön hazırlığı: klonlanan projelerin kaynak incelemesi

2026-11-15. Kullanıcı isteği: projeleri Documents'a klonlayıp incelemek; uygulama tasarımını daha sonra belirlemek. Bu görevde telefon/ADB kullanılmadı, VEXA/FEX/DXVK kaynakları değiştirilmedi, yeni katman etkinleştirilmedi ve derleme/performans testi yapılmadı.

## Yerel kopyalar ve kimlik

- `C:/Users/zeytu/Documents/bcn_layer`: https://github.com/leegao/bcn_layer ; HEAD `50993a2d51772567de9c36de4d523652773f0899`.
- `C:/Users/zeytu/Documents/etc2_encode`: https://github.com/leegao/etc2_encode ; HEAD `a32883c1f5f66358403060e1f180714ee241dae6`.
- bcn_layer libGPUCounters alt modülü recursive init: `9fe9f4b3e9ee7d9ddb0274991ecf7ae9679be542`. İki ana çalışma ağacı inceleme sonunda temiz.
- Her iki ana proje MIT lisanslı. Dağıtımda alt modül ve Granite'den alınan shader bildirimleri ayrıca korunmalı; kök lisans tüm bağımlılık incelemesinin yerine geçmez.

## Hangisi?

İki proje rakip nihai ürün değil. **bcn_layer entegrasyon referansı ve encoder kaynağı olarak daha kapsamlı temel; etc2_encode algoritma/kalite geliştirme referansı.** bcn_layer kendi ASTC/ETC shader'larını zaten içeriyor ve CMake bunları derliyor. etc2_encode'u ikinci bağımsız Vulkan katmanı gibi takmak gerekmez. Kod benzerliğinden bütün dosyaların aynı revizyonda olduğunu çıkarmıyoruz.

| Alan | bcn_layer | etc2_encode |
|---|---|---|
| Vulkan katmanı/dispatch | Var | Yok; bağımsız deney programları |
| BC decoder | BC1–7 kaynakları ve runtime yolu | Deney/yardımcı kaynaklar; genel katman yok |
| ASTC/ETC encoder | Katmana entegre shader/pipeline | Shader ve deney runner'ları |
| image/view biçim uyarlama | Var, sınırlamalarla | Yok |
| GPU upload/copy enjeksiyonu | Var | Örnek Vulkan dispatch |
| Kalıcı içerik anahtarlı doku cache'i | İncelenen runtime'da bulunmadı | Bulunmadı |
| Oyun arşivi okuyucu/ilk açılış öncesi tüm oyun taraması | Yok | Yok |

## Somut kaynak yolları

1. `bcn_layer/src/bcn_layer.cpp:690-727`: `BCN_TRANSCODE_TO_ETC2`, `BCN_TRANSCODE_TO_ASTC`; gerçek ETC2/ASTC, shaderInt16 ve 8-bit shader/storage gereksinim kontrolleri. ASTC yalnız bir ayar açılınca her cihazda kullanılabilir varsayılmıyor. `:886-899` cihaz oluşturma sırasında sıkıştırma özellikleri açılıyor.
2. `src/image.cpp:55-149`: BC image yaratımını yakalayıp fiziksel hedef formatı değiştiriyor; 3D recompression açıkça dışarıda. ETC2 seçiliyse ASTC'den önce geliyor. `:152-176` image-view formatını da kaynakla uyumlu yeniden eşliyor.
3. `src/command_buffer.cpp:328-399`: upload sırasında BC->decode->encode->copy akışı. Dönüşüm oyun çalışırken komut tamponuna ekleniyor; oyun açılmadan toplu hazırlık yapan bir servis değil.
4. `src/bcn.cpp:98-143`: sRGB/UNORM kaynakları ETC2 RGBA8 veya ASTC4x4'e eşliyor. Signed BC4/5 ve BC6/HDR için geniş default eşlemeler var; bunlar şeffaf semantik uyumluluğun kanıtı değil. Normal haritaları, maskeler ve signed/HDR kaynaklar ayrı conformance testi gerektirir.
5. `src/bcn.cpp:658` ASTC compute; `:1280-1289` decode sonrası ETC2/ASTC encoder çağrıları. Kalıcı doku sıkıştırması gerçek shader koduyla uygulanmış; yalnız RGBA decode eden bir README projesi değil.
6. `src/command_buffer.cpp:592,644`: dönüştürülmüş BC kaynağından uyumsuz biçime geri kopyalama TODO, hata logu ve alttaki doğrudan copy fallback. `src/bcn_layer.cpp:1120+` GetDeviceProcAddr listesi CopyBufferToImage ve CopyImage yollarını yakalıyor; CmdCopyImageToBuffer için tamamlanmış emülasyon hook'u yok. Tabloya alttaki fonksiyon adresinin alınması readback desteği demek değildir.
7. `src/image.cpp:93-115`: caller-owned pNext format listesine const_cast ile müdahale edip geçici vector.data() yerleştiriyor. Kaynak girdisinin değişmesi ve işaretçi ömrü VEXA'ya alınmadan önce düzeltilmeli; upstream'i bütünüyle güvenli kabul etmiyoruz.
8. `src/command_buffer.cpp:352` ve `src/staging_resources.cpp:334-362`: `BCN_DUMP_BUFFERS_PATH` ile GPU tamamlandıktan sonra buffer verisi dosyaya dökülebiliyor. İsim ID/format/width/height içeriyor; kalıcı içerik hash'i, sürümlü cache anahtarı, lookup ve hit yolu yok. Genel mips/layers/pitch kaydının yerine geçmez. 2D/d==1 kısıtı var. Runtime ilk karşılaşmayı gerektirir.
9. `etc2_encode/main.cpp:160`, `astc_enc.cpp:195`: argv tabanlı toplu asset CLI'si yerine sabit test.png açan deney programları. ASTC runner `:587-594` raw block ve KTX yazıyor. Codec çekirdeğini bağımsız hazırlık aracına ayırmak mümkün görünüyor; bu çıkarım henüz derlenmiş/çalıştırılmış ürün değil.
10. `bcn_layer/CMakeLists.txt`: GLSL decoder + ETC2/ASTC encoder üretimi, glslc/xxd ve isteğe bağlı Slang; arm64 libGPUCounters bağımlılığı. Tanılama alt modülünün bir kaynak dosyası upstream'de O0 derleniyor. Üretim encoder/sunum optimizasyonundan ayrı ele alınmalı. POSIX shell/redirection/unistd bağımlılıkları nedeniyle mevcut Windows ortamında build portu ayrıca gerekebilir. Android build scripti var; bu görevde denenmedi.

## VEXA'da iki decode yolunu koordine etme zorunluluğu

Aktif DXVK `../dxvk/src/dxgi/dxgi_format.cpp:874-924` BC desteği yokken format tablosunu RGBA vb. biçimlere değiştiriyor. Dolayısıyla katman alta eklenirse orijinal BC image/upload göremeyebilir. bcn_layer yukarıya BC desteğini emüle edilmiş olarak bildirir; entegrasyonda gerçek native yetenekler ile katmanın emüle ettiği özellikler ayrılmalı. Katmanın bütün gerekli image/copy/readback sözleşmesini yerine getirdiği doğrulanmadan destek ilanını kullanmak yanlış olur. Mevcut DXVK decode fallback'iyle çift çözme/dönüştürme yapılmamalı.

Fossilize ise shader/pipeline kaydını sürdürür; doku cache'i ayrı veri deposu olmalı. Katman sırası, shader recorder'ın hangi gerçek encoder pipeline'larını gördüğü ve replay'ın doğru yeteneklerle yürüdüğü ayrıca test edilmeli. Doku cache'iyle pipeline driver.bin dosyası birleştirilmez.

## İlk oyun açılmadan önce hazırlama: mevcut ve eksik parçalar

Mevcut parçalar: GPU BC decoder, ASTC/ETC encoder shader'ları, bazı Vulkan image/view/copy hook'ları, buffer dump örneği ve offline deney runner'ları.

Bizim ekleyeceğimiz parçalar:

- GTA için arşiv/resource okuyucusu: RPF/YTD ile model içine gömülü texture dictionary'ler, güncelleme/DLC önceliği, mips/layers/format/pitch; yalnız YTD taraması bütün dokuları kapsıyor sayılmamalı. Projelerin ikisinde bu okuyucu yok.
- Bağımsız native hazırlık aracı: oyunu başlatmadan GPU işini yapıp hedef blokları diske yazma. Mevcut encoder kernel'leri temel alınabilir; runtime katmanı kendi başına oyunun dosyalarını keşfetmez.
- Cache şeması: normalize edilmiş özgün BC alt-kaynak baytları + kaynak/target format + boyutlar/mip/layer + encoder revizyon/ayarları. UUID tek başına içerik kimliği değil. ASTC dosyası pipeline cache'i kadar sürücüye bağlı bir makine kodu blob'u da değildir; codec/policy sürümü ve gerçek format desteği önemlidir.
- Runtime lookup: oyunun upload ettiği BC içeriğini aynı normalleştirme ile tanıyıp hazır blokları yükleme; padding/dilime göre farklı kopyalama aynı texture'ı kaçırmamalı. İçerik hash'i/metadata pipeline oluşturma kimliğiyle karıştırılmamalı.
- Orijinal BC kopya/readback doğruluğu ve mutable/dynamic kaynak politikası; değişiklikte cache invalidation, bounded memory/IO, cancel/resume, atomic publication.
- Lisans/provenance, bozuk cache ve source değişikliği, gerçek GPU pixel/conformance, renk/sRGB/signed/HDR/alpha kalitesi, performans testleri.

Başka oyunlara genişlemek için format-adapter arayüzü gerekir; her oyunun arşivi kendi biçiminde olabilir. İlk açılıştan önce statik dosyalar hazırlanabilir; oyun çalışırken prosedürel üretilen dokular dosya taramasıyla bulunamaz. Gerektiğinde cache miss yolu kalır.

## Öneri, henüz uygulanmış tasarım değil

bcn_layer'ı **kaynak referansı ve seçilmiş runtime/encoder parçaları** olarak kullanmak; etc2_encode'u encoder kalite/performance karşılaştırması için tutmak en güçlü seçenek. Bütünüyle hazır katmanı etkinleştirmek yerine önce API doğruluk deliklerini ve VEXA'nın mevcut DXVK decode yolunu birlikte değerlendirmek gerekir. ASTC mi ETC2 mi seçimi, telefonda gerçek feature/format sorgusu ve aynı doku setinde kalite/hız ölçümünden sonra yapılmalı.

Fossilize benzetmesi ürün akışı açısından uygun: kaynak keşfi/yakalama -> kalıcı içerik deposu -> başlangıçta hazırlık -> runtime reuse. Doku için oyun arşivi çıkarımı ve orijinal içerik kopya/readback sözleşmesi ilave gereksinim. Tamamı hazır alınan bir doku-Fossilize ürünü bulunmuş değil.

## Doğrulama

İki repo klonlandı; bcn_layer'ın sabit alt modülü indirildi. HEAD/lisans/build tanımı ve gerçek runtime/encoder/copy/dump kodu okundu. Üretim kaynakları değiştirilmedi. Build, Vulkan çalıştırma, GPU doğruluk, kalite veya hız sonucu iddia edilmiyor. Kaynaklardaki PSNR/süre örnekleri geliştiricinin test verisi; bizim cihaz ölçümü değil.
