# Barometro for Samsung Galaxy Fit 3 (`.f3x`)

Aplicativo nativo **`.f3x`** de barômetro ao vivo, altímetro barométrico de alta precisão (**fórmula internacional ISA via aproximação racional Padé 32-bit**), previsão por tendência de médio prazo, conversões de unidade e integração com o **cache de Clima da Samsung**, desenhado fielmente no **padrão visual One UI de rolagem vertical contínua** do **Samsung Galaxy Fit 3 (`SM-R390`, firmware `R390XXU0AZA3`)** via `fit3-toolkit`.

## Design Nativo One UI (Rolagem Vertical Fluida)

Construído com as mesmas medidas, cores e componentes das páginas nativas do sistema (`256 × 402` AMOLED, cartões de `254 px` com `radius = 26` na superfície `0x2124`, divisores de `1 px` `0x4a49`, tipografia Roboto branca/cinza `0xadd8` e controles no azul One UI `0x5ade`):

1. **Hero Barômetro (Topo AMOLED)**
   - Título centralizado afastado das bordas curvas do vidro, pressão filtrada por EMA em destaque (`1013.25`), cápsula de tendência com ponto semântico (`● hPa  Estavel` / `Firmando` / `Melhora!` / `Nublando` / `Chuva!` / `Seco/Bom`) e resumo `Alt · QNH`.
   - Toque no topo para forçar leitura imediata do sensor.

2. **Cartão Gráfico `60 s`**
   - Sparkline ao vivo de **20 cápsulas (`3 s/barra`)** no azul One UI (última barra em branco indicando a leitura instantânea) + variação imediata.

3. **Cartão Altímetro**
   - **Altitude relativa** (compensada pela densidade local do ar via curva troposférica ISA) e **andares estimados** (`~3,0 m/andar`) já visíveis na base da primeira dobra.
   - Linhas agrupadas de **Velocidade vertical (`m/s`)** estabilizada e recordes persistentes de **Subida** e **Descida**.

4. **Cartão Clima do Celular**
   - Lê diretamente o cache nativo de **Clima da Samsung**: cidade (sanitizador UTF-8 seguro), temperatura atual, `Max / Min`, **tradução dos 24 códigos de condição da Samsung** (`Ensolarado`, `Ceu limpo`, `Sol c/ nuvens`, `Nublado`, `Chuva`, `Tempestade`, etc.) e tendência barométrica de `30 min` (imune a falsos alertas ao subir escadas).
   - **Toque no cartão** para alternar entre múltiplas cidades sincronizadas (`1/N`) ou atualizar o cache.

5. **Cartão Unidades e Extremos**
   - Lista agrupada estilo Configurações One UI com arredondamento simétrico exato: **`mmHg`**, **`atm`**, **`inHg`**, **`psi`** e **`Min / Max`**.

6. **Cartão Ajustes One UI & Pílula Centralizada**
   - **Alerta vibratório** (`+-0.50 hPa`) com **Switch cápsula estilo One UI**.
   - **Calibração de QNH** com botões circulares `-` / `+` (`950` a `1060 hPa`; toque no valor central restaura o padrão ISA `1013.25 hPa`).
   - Botão pill centralizado (`216 px`) **Zerar** com confirmação de **2 toques** (`Confirmar?`).
   - **Gesto Voltar nativo**: deslizar para a direita em qualquer ponto sai imediatamente do app com a transição original do sistema.
   - **Persistência automática segura** (`/user/baro.dat`, formato `BAR5` retrocompatível com `BAR4`): debounce de `3 s` e auto-save ao fechar/apagar a tela.

## Endereços de firmware (`R390XXU0AZA3`, base `0x2c080000`)

- `sensor_ctrl(3, cmd, arg, out)` @ `0x2c0f06dc` — barômetro (`cmd=2` liga, `cmd=1` lê `raw[0]` como float IEEE-754 negativo em hPa, `cmd=3` desliga).
- `weather_get_info(buf, max_n, idx, &total)` @ `0x2c1098dc` — lê `WeatherInfo` (`580 bytes`, thread-safe).
- `lv_obj_set_scroll_dir(obj, 0x0c)` @ `0x2c27b610` — trava a rolagem estritamente na vertical para preservar o gesto horizontal de voltar do Window Manager.

## Compilação e Testes (freestanding ARM Cortex-M4)

Requer [`yksen/fit3-toolkit`](https://github.com/yksen/fit3-toolkit) e `arm-none-eabi-gcc`:

```bash
# Rodar suíte de testes unitários, geometria One UI e sanitizers (ASan + UBSan)
make test

# Compilar e validar o pacote instalável barometro.f3x
make f3x check FIT3_TOOLKIT=/caminho/para/fit3-toolkit
```

## Instalação

Baixe `barometro.f3x` na aba **Releases** (ou gere localmente com `make f3x`) e instale pelo `fit3-toolkit` no celular.

## Licença

Apache-2.0
