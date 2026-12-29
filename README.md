# Barometro Pro for Samsung Galaxy Fit 3 (`.f3x`)

Aplicativo nativo **`.f3x`** de barômetro ao vivo, altímetro relativo, previsão por tendência de pressão, conversões de unidade e integração com o **cache de Clima da Samsung** para **Samsung Galaxy Fit 3 (`SM-R390`, firmware `R390XXU0AZA3`)** via `fit3-toolkit`.

## Funcionalidades (4 páginas AMOLED)

1. **Barometro**
   - Pressão ao vivo (`hPa`), altitude calibrada por **QNH** (`Alt`) e valor de `QNH`.
   - Gráfico **sparkline de 20 barras** em tempo real (barra dourada = leitura atual) + **tendência** (`Estavel`, `Firmando`, `Melhora!`, `Nublando`, `Chuva!`, `Seco/Bom`).
   - Card dividido com **altitude relativa (`Relativo`)** e **andares estimados** (`~3,0 m/andar`).
   - Toque no card principal para forçar leitura imediata.

2. **Altimetro**
   - Altitude relativa em destaque, andares e **velocidade vertical (`m/s`)**.
   - Recordes de **Subida** e **Descida** + altitude absoluta (`Alt`) com o QNH atual.
   - **Alerta vibratório** opcional (`ON/OFF` com LED indicador): vibra ao variar ≥ `0.50 hPa` (~`4,2 m`).
   - Botão **Salvar** persiste referência, `QNH`, `Min`/`Max` e alerta em `/user/baro.dat`.

3. **Unidades**
   - Grade 2×2 ao vivo: **`mmHg`**, **`atm`**, **`inHg`** e **`psi`**.
   - **`Min` / `Max` / `dP`** (variação no histórico).
   - Calibração manual de **`QNH`** (`-` / `+` em passos de `1 hPa`, salva automaticamente).

4. **Clima**
   - Lê diretamente o cache nativo de **Clima da Samsung** sincronizado do celular: cidade (ASCII sanitizado), temperatura atual, `Max / Min` e código do ícone (`Dia/Noite`).
   - Exibe lado a lado pressão (`hPa`), tendência barométrica e `dP`.
   - Toque no card para recarregar o cache imediatamente (também atualiza a cada 60 s).

## Endereços de firmware (`R390XXU0AZA3`, base `0x2c080000`)

- `sensor_ctrl(3, cmd, arg, out)` @ `0x2c0f06dc` — barômetro (`cmd=2` liga, `cmd=1` lê `raw[0]` como float negativo em hPa, `cmd=3` desliga).
- `weather_get_info(buf, max_n, idx, &total)` @ `0x2c1098dc` — lê `WeatherInfo` (`580 bytes`, thread-safe):
  - `+20` (`u8`): escala (`0` = C, `1` = F)
  - `+29` (`char[]`): cidade
  - `+221` (`u8`): ícone/condição
  - `+228 / +230 / +232` (`i16`): temperatura atual / máx / mín
  - `+264` (`u8`): dia (`1`) / noite (`0`)

## Compilação (freestanding ARM Cortex-M4)

Requer [`yksen/fit3-toolkit`](https://github.com/yksen/fit3-toolkit) e `arm-none-eabi-gcc`:

```bash
python3 src/f3x/build_f3x.py baro_probe.c barometro.f3x --name "Barometro" --icon icon.png
python3 src/f3x/build_f3x.py --check barometro.f3x
```

## Instalação

Baixe `barometro.f3x` na aba **Releases** e instale pelo `fit3-toolkit` no celular.

> **Dica para a página Clima:** mantenha o app nativo de Clima da Samsung (`com.sec.android.daemonapp`) habilitado no celular e sincronizado com o Galaxy Wearable.

## Licença

Apache-2.0
