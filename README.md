# Kernel Grubu - İşletim Sistemleri Dönem Projesi

Sakarya Üniversitesi Bilgisayar Mühendisliği, 2026-2027 Güz

Sınırlı tamponlar üzerinde çalışan çok iş parçacıklı bir üretici-tüketici sistemi. Program, bekleme grafiği (wait-for graph) ile kilitlenmeleri çalışma sırasında tespit eder ve çözer, sonunda performans raporu yazdırır. C dilinde, POSIX iş parçacıkları (pthread) ile yazılmıştır.

## Derleme ve çalıştırma

Linux veya WSL üzerinde `gcc` ve `make` gerekir.

```sh
make
./uygulama configs/deney1.cfg
```

Olay logu varsayılan olarak `calisma.log` dosyasına yazılır. Başka bir dosya için ikinci parametre verilir:

```sh
./uygulama configs/deney3.cfg deney3.log
```

| Komut | Görevi |
|---|---|
| `make` | Programı derler (`uygulama`) |
| `make tsan` | Yarış durumu denetimli (ThreadSanitizer) sürümü derler (`uygulama_tsan`) |
| `make clean` | Derleme çıktılarını siler |

## Yapılandırma dosyası

```
A[22]     // A tamponunun boyutu
B[12]     // B tamponunun boyutu
t:20      // çalışma süresi (sn)

P1>A      // P1, A tamponuna üretir
P2>B      // P2, B tamponuna üretir
A>C1      // C1, A tamponundan tüketir
B>C2>A    // C2, B'den alır ve A'ya ekler (zincir tüketici)

P1:2      // P1 her öğeden sonra 2 ms bekler
P2:3
C1:2
C2:3
```

- En az 3 iş parçacığı tanımlanmalıdır. Satırların sırası önemli değildir.
- Süresi yazılmayan iş parçacığı için uyarı verilir ve 2 ms kullanılır.
- `mode:deadlock` satırı isteğe bağlıdır. Zincir tüketicilerin iki tamponun kilidini birlikte tutmasını sağlayarak yapay kilitlenme oluşturur (Deney 3).

## Deneyler

Her deney 60 saniye sürer. Yapılandırmalar `configs/`, terminal çıktıları `outputs/` klasöründedir.

| Deney | Üretici | Tüketici | Tampon |
|---|---|---|---|
| 1. Düşük yük | 2 (10 ms) | 2 (10 ms) | A[6] |
| 2. Yüksek yük | 10 (10 ms) | 10 (10 ms) | A[20] |
| 3. Kilitlenme | 4 (10 ms) | 5 (10 ms) | A[5], B[5] |
| 4. Darboğaz | 4 (50 ms) | 10 (10 ms) | A[5] |
| 5. Döngüsel bağımlılık | 2 (100 ms) | 10 (10 ms) | A[5], B[5] |

`outputs/ornek_log.txt`, Deney 3 yapılandırmasıyla alınan bir olay logunun ilk 200 satırıdır.

## Dizin yapısı

| Yol | İçerik |
|---|---|
| `src/main.c` | Başlatma, süre takibi, düzenli kapanış, tampon denetimi |
| `src/config.c` | Yapılandırma dosyası ayrıştırıcısı |
| `src/producer.c`, `src/consumer.c` | Üretici, tüketici ve zincir tüketici |
| `src/buffer.c` | Sınırlı tampon |
| `src/sync.c` | Kilit ve bekleme katmanı |
| `src/deadlock.c` | Bekleme grafiği, döngü tespiti ve kurtarma |
| `src/metrics.c` | Performans ölçümleri ve raporu |
| `src/common/utils.c` | Zaman, uyku ve log yardımcıları |
| `tests/` | Kilitlenme tespiti birim testleri |
| `configs/`, `outputs/` | Deney yapılandırmaları ve çıktıları |
| `docs/REPORT.pdf` | Teknik rapor |

Birim testleri şöyle çalıştırılır:

```sh
gcc -std=gnu11 -pthread -Isrc tests/deadlock_test.c src/deadlock.c src/sync.c src/common/utils.c -o build/deadlock_test
./build/deadlock_test
```

## Grup üyeleri

| Üye | Öğrenci No | Sorumluluk | 
|---|---|---|
| Yaren Naz Kahyaoğlu | B241210094| Tampon, senkronizasyon, loglama, ana program, Makefile |
| Serinay Kuyu | B241210030|  Yapılandırma ayrıştırıcısı, üretici ve tüketici, Deney 1, 2, 4 |
| Yaren Ceylan | B241210090 | Kilitlenme tespiti, performans ölçümleri, Deney 3, 5 |
