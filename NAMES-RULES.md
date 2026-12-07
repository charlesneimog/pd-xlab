# **Convenções de nomenclatura do xlab**

## **1. Prefixo da biblioteca**

Todos os objetos nativos do xlab devem começar com `x.`.

Exceções para subsistemas com identidade própria, como `dddd.*` e `u.*`.

## **2. Estrutura dos nomes**

Adotar duas estruturas principais:

- `x.<escape><objeto></escape>` — objetos independentes.
- `x.<escape><família>.<objeto></escape>` — objetos pertencentes a uma família funcional.

Exemplos:

```
x.kalman
x.glass~
x.rev.cloudseed~
x.loris.analyzer
x.array.sum
```

## **3. Famílias antes das especializações**

Organizar do conceito mais geral para o mais específico.

| Preferir                | Evitar                  |
| ----------------------- | ----------------------- |
| `x.rev.comb~`           | `x.comb.rev~`           |
| `x.record.infinite~`    | `x.infinite.record~`    |
| `x.pitchshift.stretch~` | `x.stretch.pitchshift~` |

## **4. Agrupamento por finalidade**

As famílias devem representar a finalidade do objeto, e não necessariamente sua implementação técnica.

Por exemplo, um objeto de reverberação baseado em FFT pertence à família `x.rev.*`, não necessariamente à família `x.fft.*`.

## **5. Interfaces gráficas**

Não utilizar `gui` apenas para indicar que um objeto possui interface gráfica.

| Preferir     | Evitar           |
| ------------ | ---------------- |
| `x.keyboard` | `x.gui.keyboard` |
| `x.plot`     | `x.gui.plot`     |
| `x.dac`      | `x.gui.dac`      |
| `x.graph`    | `x.gui.graph`    |

## **6. Separadores**

- `.` separa níveis hierárquicos.
- `-` separa palavras dentro de um mesmo nível, quando necessário.
- `~` permanece no final dos objetos com processamento ou portas de sinal.

```
x.ji.arith-mean
x.ji.prime-decomposition
x.rev.fdn~
x.loris.synth~
```

## **7. Idioma e estilo**

- Utilizar inglês.
- Utilizar exclusivamente letras minúsculas.
- Evitar abreviações obscuras.
- Permitir abreviações consolidadas, como `fft`, `lufs`, `midi`, `yin`, `ji` e `fdn`.
- Preferir singular para nomes de famílias.

## **8. Operações de conversão**

Utilizar `2` para conversões diretas entre unidades, formatos ou representações.

```
x.ms2samp
x.samp2ms
x.loris2dddd
x.dddd2loris
x.xml2scofo
```

## **9. Famílias somente quando necessárias**

Não criar namespaces artificiais para reproduzir todas as categorias da documentação.

Por exemplo, manter:

```
x.kalman
x.depth~
x.glass~
x.entropy
x.yin~
```

Em vez de:

```
x.statistics.kalman
x.spatial.depth~
x.synthesis.glass~
x.statistics.entropy
x.analysis.yin~
```

## **10. Compatibilidade**

Ao renomear objetos públicos:

- Manter o nome anterior como alias depreciado.
- Emitir um aviso indicando o novo nome.
- Utilizar exclusivamente o novo nome na documentação e nos exemplos.

**Princípio fundamental:** o nome de um objeto deve indicar o que ele faz para o usuário, e não como ele foi implementado internamente.
