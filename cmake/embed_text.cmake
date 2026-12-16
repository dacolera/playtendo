# Gera um .inc com o conteudo de um arquivo texto como std::string_view.
# Uso: cmake -DIN=arquivo -DOUT=saida.inc -DNAME=simbolo -P embed_text.cmake
file(READ "${IN}" content)
file(WRITE "${OUT}" "#include <string_view>\nconstexpr std::string_view ${NAME} = R\"EMBED(${content})EMBED\";\n")
